#include "csi2sim/csi2/encoder.hpp"

#include "csi2sim/csi2/payload.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace csi2sim::csi2 {

Encoder::Encoder(EncoderConfig cfg, std::vector<Fault> faults)
    : m_cfg(cfg), m_faults(std::move(faults)) {}

void Encoder::short_packet(EncodedFrame &out, DataType dt, uint16_t wc) {
  const auto off = static_cast<uint32_t>(out.bytes.size());
  out.bytes.resize(off + kHeaderBytes);
  write_header({m_cfg.vc, dt, wc}, out.bytes.data() + off);
  out.packets.push_back({off, kHeaderBytes});
}

void Encoder::encode(const Frame &frame, EncodedFrame &out) {
  const auto &fmt = frame.format();
  const DataType dt = data_type_for(fmt.format);
  const size_t wc = payload_size(fmt.format, fmt.width);
  const uint16_t fnum =
      m_cfg.frame_numbers ? static_cast<uint16_t>(m_frames % 65535 + 1) : 0;
  const size_t per_line =
      kHeaderBytes + wc + kFooterBytes + (m_cfg.line_sync_packets ? 8 : 0);

  out.bytes.clear();
  out.packets.clear();
  out.bytes.reserve((per_line * fmt.height) + (2 * size_t{kHeaderBytes}));
  out.packets.reserve(fmt.height * (m_cfg.line_sync_packets ? 3 : 1) + 2);

  short_packet(out, DataType::FrameStart, fnum);
  apply_faults(out, PacketSelect::FrameStart, 0, out.packets.size() - 1);

  for (uint32_t y = 0; y < fmt.height; ++y) {
    const auto line_no = static_cast<uint16_t>(y + 1);
    if (m_cfg.line_sync_packets) {
      short_packet(out, DataType::LineStart, line_no);
    }

    const auto off = static_cast<uint32_t>(out.bytes.size());
    const auto size = static_cast<uint32_t>(kHeaderBytes + wc + kFooterBytes);
    out.bytes.resize(off + size);
    uint8_t *p = out.bytes.data() + off;
    write_header({m_cfg.vc, dt, static_cast<uint16_t>(wc)}, p);
    pack_line(frame, y, {p + kHeaderBytes, wc});
    const uint16_t crc = crc16({p + kHeaderBytes, wc});
    p[kHeaderBytes + wc] = static_cast<uint8_t>(crc);
    p[kHeaderBytes + wc + 1] = static_cast<uint8_t>(crc >> 8);
    out.packets.push_back({off, size});
    apply_faults(out, PacketSelect::Line, y, out.packets.size() - 1);

    if (m_cfg.line_sync_packets) {
      short_packet(out, DataType::LineEnd, line_no);
    }
  }

  short_packet(out, DataType::FrameEnd, fnum);
  apply_faults(out, PacketSelect::FrameEnd, 0, out.packets.size() - 1);
  ++m_frames;
}

void Encoder::apply_faults(EncodedFrame &out, PacketSelect sel, uint32_t line,
                           size_t idx) {
  if (m_faults.empty()) {
    return;
  }
  for (const Fault &f : m_faults) {
    if (f.frame != m_frames || f.packet != sel) {
      continue;
    }
    if (sel == PacketSelect::Line && f.line != line) {
      continue;
    }
    if (idx >= out.packets.size() || idx != out.packets.size() - 1) {
      return; // dropped already
    }

    PacketSpan &span = out.packets[idx];
    uint8_t *p = out.bytes.data() + span.offset;
    const uint32_t payload =
        span.size > kHeaderBytes ? span.size - kHeaderBytes - kFooterBytes : 0;
    auto flip_header_bit = [&](uint32_t bit) {
      if (bit < 24) {
        p[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
      } else if (bit < 30) {
        p[3] ^= static_cast<uint8_t>(1u << (bit - 24));
      }
    };

    switch (f.kind) {
    case FaultKind::FlipHeaderBit:
      flip_header_bit(f.param);
      break;
    case FaultKind::FlipHeaderTwoBits:
      flip_header_bit(f.param);
      flip_header_bit(f.param + 1);
      break;
    case FaultKind::FlipPayloadByte:
      if (f.param < payload) {
        p[kHeaderBytes + f.param] ^= 0x01;
      }
      break;
    case FaultKind::TruncatePayload: {
      const uint32_t n = std::min(f.param, payload);
      if (payload == 0) {
        break;
      }
      span.size = kHeaderBytes + payload - n; // CRC removed too
      out.bytes.resize(span.offset + span.size);
      break;
    }
    case FaultKind::DropPacket:
      out.bytes.resize(span.offset);
      out.packets.pop_back();
      break;
    }
  }
}

} // namespace csi2sim::csi2
