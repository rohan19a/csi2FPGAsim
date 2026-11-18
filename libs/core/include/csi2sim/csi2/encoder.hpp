#ifndef CSI2SIM_CSI2_ENCODER_HPP
#define CSI2SIM_CSI2_ENCODER_HPP

#include "csi2sim/csi2/packet.hpp"
#include "csi2sim/frame.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace csi2sim::csi2 {

struct EncoderConfig {
  uint8_t vc = 0;
  bool line_sync_packets = false; ///< emit LS/LE around each line
  bool frame_numbers = true; ///< FS/FE WC = frame counter (1..65535), else 0
};

enum class FaultKind : uint8_t {
  /// param = header bit 0..29 (0..23 data, 24..29 ECC) -> ECC corrects
  FlipHeaderBit,
  /// flips bits param and param+1 (param 0..22) -> uncorrectable
  FlipHeaderTwoBits,
  /// param = payload byte index (long packets) -> CRC error
  FlipPayloadByte,
  /// remove param payload bytes and the CRC -> truncated
  TruncatePayload,
  DropPacket, ///< packet not sent
};

enum class PacketSelect : uint8_t { FrameStart, FrameEnd, Line };

/// A scheduled fault. `frame` is the 0-based index of the encoded frame; `line`
/// is the 0-based line when packet == Line.
struct Fault {
  uint32_t frame = 0;
  PacketSelect packet = PacketSelect::Line;
  uint32_t line = 0;
  FaultKind kind = FaultKind::FlipPayloadByte;
  uint32_t param = 0;
};

/// One packet within EncodedFrame::bytes. At PPI level each packet is one HS
/// burst.
struct PacketSpan {
  uint32_t offset = 0;
  uint32_t size = 0;
};

struct EncodedFrame {
  std::vector<uint8_t> bytes;
  std::vector<PacketSpan> packets;

  std::span<const uint8_t> packet(size_t i) const {
    return {bytes.data() + packets[i].offset, packets[i].size};
  }
};

class Encoder {
public:
  explicit Encoder(EncoderConfig cfg = {}, std::vector<Fault> faults = {});

  /// Encode one frame (FS, [LS], line, [LE] ..., FE). Reuses out's capacity.
  void encode(const Frame &frame, EncodedFrame &out);

  uint32_t frames_encoded() const { return m_frames; }
  const EncoderConfig &config() const { return m_cfg; }

private:
  void short_packet(EncodedFrame &out, DataType dt, uint16_t wc);
  void apply_faults(EncodedFrame &out, PacketSelect sel, uint32_t line,
                    size_t packet_index);

  EncoderConfig m_cfg;
  std::vector<Fault> m_faults;
  uint32_t m_frames = 0;
};

} // namespace csi2sim::csi2

#endif // CSI2SIM_CSI2_ENCODER_HPP
