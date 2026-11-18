#include "csi2sim/csi2/packet.hpp"

#include <array>

namespace csi2sim::csi2 {

namespace {

// Column i = parity bits covering data bit i (CSI-2 v1.3 ECC generation table).
constexpr std::array<uint8_t, 24> kSyndromes = {
    0x07, 0x0B, 0x0D, 0x0E, 0x13, 0x15, 0x16, 0x19, 0x1A, 0x1C, 0x23, 0x25,
    0x26, 0x29, 0x2A, 0x2C, 0x31, 0x32, 0x34, 0x38, 0x1F, 0x2F, 0x37, 0x3B,
};

// Per-byte ECC contribution tables: kByteEcc[k][b] = ECC of byte b placed at
// byte lane k.
constexpr auto make_byte_ecc() {
  std::array<std::array<uint8_t, 256>, 3> t{};
  for (unsigned k = 0; k < 3; ++k) {
    for (unsigned b = 0; b < 256; ++b) {
      uint8_t e = 0;
      for (unsigned i = 0; i < 8; ++i) {
        if (b >> i & 1) {
          e ^= kSyndromes[8 * k + i];
        }
      }
      t[k][b] = e;
    }
  }
  return t;
}
constexpr auto kByteEcc = make_byte_ecc();

constexpr auto make_crc_table() {
  std::array<uint16_t, 256> t{};
  for (unsigned b = 0; b < 256; ++b) {
    auto c = static_cast<uint16_t>(b);
    for (int i = 0; i < 8; ++i) {
      c = (c & 1) ? static_cast<uint16_t>((c >> 1) ^ 0x8408) : c >> 1;
    }
    t[b] = c;
  }
  return t;
}
constexpr auto kCrcTable = make_crc_table();

} // namespace

DataType data_type_for(PixelFormat f) {
  switch (f) {
  case PixelFormat::Raw8:
    return DataType::Raw8;
  case PixelFormat::Raw10:
    return DataType::Raw10;
  case PixelFormat::Raw12:
    return DataType::Raw12;
  case PixelFormat::Rgb888:
    return DataType::Rgb888;
  case PixelFormat::Yuv422_8:
    return DataType::Yuv422_8;
  }
  return DataType::Raw8;
}

uint8_t ecc(uint32_t d) {
  return kByteEcc[0][d & 0xFF] ^ kByteEcc[1][(d >> 8) & 0xFF] ^
         kByteEcc[2][(d >> 16) & 0xFF];
}

uint8_t ecc_syndrome(unsigned bit) { return bit < 24 ? kSyndromes[bit] : 0; }

uint16_t crc16(std::span<const uint8_t> data) {
  uint16_t c = 0xFFFF;
  for (const uint8_t b : data) {
    c = static_cast<uint16_t>((c >> 8) ^ kCrcTable[(c ^ b) & 0xFF]);
  }
  return c;
}

void write_header(const PacketHeader &h, uint8_t out[kHeaderBytes]) {
  const auto di = static_cast<uint8_t>((h.vc & 0x3) << 6 |
                                       (static_cast<uint8_t>(h.dt) & 0x3F));
  out[0] = di;
  out[1] = static_cast<uint8_t>(h.wc);
  out[2] = static_cast<uint8_t>(h.wc >> 8);
  out[3] = ecc(uint32_t{di} | uint32_t{out[1]} << 8 | uint32_t{out[2]} << 16);
}

HeaderDecode read_header(const uint8_t in[kHeaderBytes]) {
  uint32_t d = uint32_t{in[0]} | uint32_t{in[1]} << 8 | uint32_t{in[2]} << 16;
  const uint8_t syndrome = (ecc(d) ^ in[3]) & 0x3F;

  HeaderDecode r;
  if (syndrome != 0) {
    r.ecc = EccResult::Uncorrectable;
    if ((syndrome & (syndrome - 1)) == 0) {
      r.ecc = EccResult::Corrected; // error in an ECC bit; data is fine
    } else {
      for (unsigned i = 0; i < 24; ++i) {
        if (kSyndromes[i] == syndrome) {
          d ^= 1u << i;
          r.ecc = EccResult::Corrected;
          break;
        }
      }
    }
  }
  r.header.vc = static_cast<uint8_t>((d >> 6) & 0x3);
  r.header.dt = static_cast<DataType>(d & 0x3F);
  r.header.wc = static_cast<uint16_t>(d >> 8);
  return r;
}

} // namespace csi2sim::csi2
