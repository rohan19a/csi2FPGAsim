#ifndef CSI2SIM_CSI2_PACKET_HPP
#define CSI2SIM_CSI2_PACKET_HPP

#include "csi2sim/frame.hpp"

#include <cstdint>
#include <span>

namespace csi2sim::csi2 {

enum class DataType : uint8_t {
  FrameStart = 0x00,
  FrameEnd = 0x01,
  LineStart = 0x02,
  LineEnd = 0x03,
  Yuv422_8 = 0x1E,
  Rgb888 = 0x24,
  Raw8 = 0x2A,
  Raw10 = 0x2B,
  Raw12 = 0x2C,
};

constexpr bool is_short(DataType dt) {
  return static_cast<uint8_t>(dt) <= 0x0F;
}
DataType data_type_for(PixelFormat);

inline constexpr uint8_t kSyncByte = 0xB8;
inline constexpr uint32_t kHeaderBytes = 4;
inline constexpr uint32_t kFooterBytes = 2;

struct PacketHeader {
  uint8_t vc = 0; ///< 0..3
  DataType dt = DataType::FrameStart;
  uint16_t wc = 0; ///< word count (long) or data field (short)
  bool operator==(const PacketHeader &) const = default;
};

/// 6-bit Hamming ECC over D[23:0] = {WC, DI} (CSI-2 v1.3; result bits 7:6 are
/// zero).
uint8_t ecc(uint32_t d24);

/// Syndrome of data bit i (the ECC of a word with only bit i set). Exposed for
/// tests.
uint8_t ecc_syndrome(unsigned bit);

/// CSI-2 payload CRC: x^16+x^12+x^5+1, LSB-first (0x8408 reflected), seed
/// 0xFFFF, no final XOR.
uint16_t crc16(std::span<const uint8_t> data);

/// Serialise to wire order: DI, WC[7:0], WC[15:8], ECC.
void write_header(const PacketHeader &h, uint8_t out[kHeaderBytes]);

enum class EccResult : uint8_t { Ok, Corrected, Uncorrectable };

struct HeaderDecode {
  PacketHeader header;
  EccResult ecc = EccResult::Ok;
};

/// Parse and error-correct a 4-byte header. Bits 7:6 of the ECC byte are
/// ignored.
HeaderDecode read_header(const uint8_t in[kHeaderBytes]);

} // namespace csi2sim::csi2

#endif // CSI2SIM_CSI2_PACKET_HPP
