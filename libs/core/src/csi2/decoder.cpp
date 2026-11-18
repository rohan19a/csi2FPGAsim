#include "csi2sim/csi2/decoder.hpp"

#include "csi2sim/csi2/payload.hpp"

#include <utility>

namespace csi2sim::csi2 {

Decoder::Decoder(FrameFormat expected, uint8_t vc)
    : m_fmt(expected), m_vc(vc), m_dt(data_type_for(expected.format)),
      m_wc(payload_size(expected.format, expected.width)), m_cur(expected) {}

void Decoder::push_burst(std::span<const uint8_t> b) {
  size_t pos = 0;
  while (pos + kHeaderBytes <= b.size()) {
    const HeaderDecode hd = read_header(b.data() + pos);
    ++m_stats.packets;
    if (hd.ecc == EccResult::Uncorrectable) {
      ++m_stats.ecc_uncorrectable;
      return; // length unknown: rest of the burst is lost
    }
    if (hd.ecc == EccResult::Corrected) {
      ++m_stats.ecc_corrected;
    }
    const PacketHeader &h = hd.header;

    if (is_short(h.dt)) {
      pos += kHeaderBytes;
      if (h.vc != m_vc) {
        continue;
      }
      switch (h.dt) {
      case DataType::FrameStart:
        if (m_in_frame) {
          ++m_stats.fs_without_fe; // previous frame abandoned
        }
        m_in_frame = true;
        m_frame_number = h.wc;
        m_line = 0;
        break;
      case DataType::FrameEnd:
        if (!m_in_frame) {
          ++m_stats.fe_without_fs;
          break;
        }
        if (m_line != m_fmt.height) {
          ++m_stats.line_count_errors;
        }
        if (h.wc != m_frame_number) {
          ++m_stats.frame_number_errors;
        }
        // copy: m_cur keeps its buffer for the next frame
        m_done.push_back(m_cur);
        ++m_stats.frames;
        m_in_frame = false;
        break;
      default: // LS/LE and generic short packets: nothing to check in v1
        break;
      }
      continue;
    }

    // Long packet.
    const size_t need = kHeaderBytes + size_t{h.wc} + kFooterBytes;
    if (pos + need > b.size()) {
      ++m_stats.truncated_packets;
      return;
    }
    const uint8_t *payload = b.data() + pos + kHeaderBytes;
    pos += need;
    if (h.vc != m_vc) {
      continue;
    }
    if (h.dt != m_dt) {
      ++m_stats.unexpected_data_type;
      continue;
    }
    if (h.wc != m_wc) {
      ++m_stats.word_count_errors;
      continue;
    }
    const auto crc =
        static_cast<uint16_t>(payload[h.wc] | payload[h.wc + 1] << 8);
    if (crc16({payload, h.wc}) != crc) {
      ++m_stats.crc_errors;
    }

    ++m_stats.lines;
    if (!m_in_frame || m_line >= m_fmt.height) {
      ++m_stats.line_count_errors;
      continue;
    }
    unpack_line({payload, h.wc}, m_cur, m_line++);
  }
}

bool Decoder::pop_frame(Frame &out) {
  if (m_done.empty()) {
    return false;
  }
  out = std::move(m_done.front());
  m_done.pop_front();
  return true;
}

} // namespace csi2sim::csi2
