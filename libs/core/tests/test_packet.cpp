#include "csi2sim/csi2/packet.hpp"

#include <doctest.h>

#include <set>
#include <vector>

using namespace csi2sim::csi2;

TEST_CASE("CRC-16 matches the CSI-2 specification examples") {
  const std::vector<uint8_t> a = {
      0xFF, 0x00, 0x00, 0x02, 0xB9, 0xDC, 0xF3, 0x72, 0xBB, 0xD4, 0xB8, 0x5A,
      0xC8, 0x75, 0xC2, 0x7C, 0x81, 0xF8, 0x05, 0xDF, 0xFF, 0x00, 0x00, 0x01};
  const std::vector<uint8_t> b = {
      0xFF, 0x00, 0x00, 0x00, 0x1E, 0xF0, 0x1E, 0xC7, 0x4F, 0x82, 0x78, 0xC5,
      0x82, 0xE0, 0x8C, 0x70, 0xD2, 0x3C, 0x78, 0xE9, 0xFF, 0x00, 0x00, 0x01};
  CHECK(crc16(a) == 0x00F0);
  CHECK(crc16(b) == 0xE569);
}

TEST_CASE("ECC syndromes form a single-error-correcting code") {
  std::set<uint8_t> seen;
  for (unsigned i = 0; i < 24; ++i) {
    const uint8_t s = ecc_syndrome(i);
    CHECK(s != 0);
    CHECK((s & (s - 1)) != 0); // not a single ECC bit
    CHECK(s < 0x40);
    seen.insert(s);
    CHECK(ecc(1u << i) == s);
  }
  CHECK(seen.size() == 24);
}

TEST_CASE("header round-trips and corrects every single-bit error") {
  const PacketHeader h{2, DataType::Raw10, 0x1234};
  uint8_t w[4];
  write_header(h, w);
  CHECK(w[0] == ((2 << 6) | 0x2B));
  CHECK(w[1] == 0x34);
  CHECK(w[2] == 0x12);
  CHECK((w[3] & 0xC0) == 0);

  auto r = read_header(w);
  CHECK(r.ecc == EccResult::Ok);
  CHECK(r.header == h);

  for (unsigned bit = 0; bit < 30; ++bit) {
    uint8_t c[4] = {w[0], w[1], w[2], w[3]};
    c[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
    auto rc = read_header(c);
    CAPTURE(bit);
    CHECK(rc.ecc == EccResult::Corrected);
    CHECK(rc.header == h);
  }
}

TEST_CASE("adjacent double-bit header errors are detected") {
  uint8_t w[4];
  write_header({0, DataType::Yuv422_8, 1280}, w);
  for (unsigned bit = 0; bit < 23; ++bit) {
    uint8_t c[4] = {w[0], w[1], w[2], w[3]};
    c[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
    c[(bit + 1) / 8] ^= static_cast<uint8_t>(1u << ((bit + 1) % 8));
    CAPTURE(bit);
    CHECK(read_header(c).ecc == EccResult::Uncorrectable);
  }
}
