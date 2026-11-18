#include "csi2sim/phy/ppi.hpp"

#include "csi2sim/error.hpp"

#include <algorithm>

namespace csi2sim::phy {

void PpiConfig::validate() const {
  if (lanes < 1 || lanes > 4) {
    throw Error("PpiConfig: lanes must be 1..4");
  }
  if (lp_gap_cycles < 1) {
    throw Error("PpiConfig: lp_gap_cycles must be >= 1 (bursts are delimited "
                "by idle lanes)");
  }
}

// ---- PpiTransmitter ---------------------------------------------------------

PpiTransmitter::PpiTransmitter(io::FrameSource &src, csi2::Encoder &enc,
                               PpiConfig cfg)
    : m_src(src), m_enc(enc), m_cfg(cfg) {
  m_cfg.validate();
}

bool PpiTransmitter::start_burst() {
  while (!m_have_frame || m_pkt >= m_ef.packets.size()) {
    if (m_have_frame) { // finished a frame whose packets were all dropped
      m_have_frame = false;
      continue;
    }
    if (m_done || !m_src.next(m_frame)) {
      m_done = true;
      return false;
    }
    m_enc.encode(m_frame, m_ef);
    m_pkt = 0;
    m_have_frame = true;
    if (m_ef.packets.empty()) {
      ++m_frames;
    }
  }

  const auto &span = m_ef.packets[m_pkt];
  m_burst = m_ef.bytes.data() + span.offset;
  const uint32_t n = m_cfg.lanes;
  m_burst_cycles = 0;
  for (uint32_t i = 0; i < n; ++i) {
    m_lane_len[i] = span.size > i ? (span.size - i + n - 1) / n : 0;
    // lead cycle + bytes + trail cycle, delayed by skew
    m_burst_cycles =
        std::max(m_burst_cycles, m_cfg.lane_skew[i] + m_lane_len[i] + 2);
  }
  m_burst_pos = 0;
  m_in_burst = true;
  return true;
}

PpiCycle PpiTransmitter::next() {
  PpiCycle c;
  if (m_gap > 0) {
    --m_gap;
    return c;
  }
  if (!m_in_burst && !start_burst()) {
    return c;
  }

  const uint32_t n = m_cfg.lanes;
  for (uint32_t i = 0; i < n; ++i) {
    // j = lane byte index this cycle; j == -1 is the lead cycle, j == len the
    // trail cycle
    const int64_t j = int64_t{m_burst_pos} - m_cfg.lane_skew[i] - 1;
    const int64_t len = m_lane_len[i];
    if (j < -1 || j > len) {
      continue;
    }
    c.active |= static_cast<uint8_t>(1u << i);
    if (j >= 0 && j < len) {
      c.valid |= static_cast<uint8_t>(1u << i);
      c.data |= uint32_t{m_burst[j * n + i]} << (8 * i);
      if (j == 0) {
        c.sync |= static_cast<uint8_t>(1u << i);
      }
    }
  }

  if (++m_burst_pos >= m_burst_cycles) {
    m_in_burst = false;
    ++m_bursts;
    m_gap = m_cfg.lp_gap_cycles;
    if (++m_pkt >= m_ef.packets.size()) {
      m_have_frame = false;
      ++m_frames;
      m_gap += m_cfg.frame_gap_cycles;
    }
  }
  return c;
}

// ---- PpiReceiver ------------------------------------------------------------

PpiReceiver::PpiReceiver(csi2::Decoder &dec, uint8_t lanes)
    : m_dec(dec), m_lanes(lanes) {
  if (lanes < 1 || lanes > 4) {
    throw Error("PpiReceiver: lanes must be 1..4");
  }
  for (auto &v : m_lane_bytes) {
    v.reserve(1 << 14);
  }
}

void PpiReceiver::push(const PpiCycle &c) {
  const auto lane_mask = static_cast<uint8_t>((1u << m_lanes) - 1);
  if ((c.active & lane_mask) == 0) {
    if (m_in_burst) {
      end_burst();
    }
    return;
  }
  m_in_burst = true;
  for (uint32_t i = 0; i < m_lanes; ++i) {
    if (!(c.valid >> i & 1)) {
      continue;
    }
    if (m_lane_bytes[i].empty()) {
      m_lane_synced[i] = c.sync >> i & 1;
    }
    m_lane_bytes[i].push_back(static_cast<uint8_t>(c.data >> (8 * i)));
  }
}

void PpiReceiver::end_burst() {
  m_in_burst = false;
  ++m_stats.bursts;

  size_t total = 0;
  bool ok = true;
  for (uint32_t i = 0; i < m_lanes; ++i) {
    total += m_lane_bytes[i].size();
    if (!m_lane_bytes[i].empty() && !m_lane_synced[i]) {
      ok = false;
    }
  }
  // Round-robin distribution means lane sizes are non-increasing and differ by
  // <= 1.
  for (uint32_t i = 1; i < m_lanes; ++i) {
    const size_t a = m_lane_bytes[i - 1].size(), b = m_lane_bytes[i].size();
    if (b > a || a - b > 1) {
      ok = false;
    }
  }
  if (!ok) {
    ++m_stats.lane_errors;
  }

  m_merged.clear();
  for (size_t k = 0; k < total; ++k) {
    const auto &lane = m_lane_bytes[k % m_lanes];
    if (k / m_lanes >= lane.size()) {
      break; // inconsistent lanes: stop at the first hole
    }
    m_merged.push_back(lane[k / m_lanes]);
  }
  for (uint32_t i = 0; i < m_lanes; ++i) {
    m_lane_bytes[i].clear();
  }
  if (m_observer) {
    m_observer(m_merged);
  }
  m_dec.push_burst(m_merged);
}

} // namespace csi2sim::phy
