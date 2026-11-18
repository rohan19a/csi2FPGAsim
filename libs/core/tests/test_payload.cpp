#include "csi2sim/csi2/payload.hpp"
#include "csi2sim/rng.hpp"

#include <doctest.h>

#include <vector>

using namespace csi2sim;
using namespace csi2sim::csi2;

namespace {
Frame random_frame(FrameFormat fmt, uint64_t seed) {
  Frame f(fmt);
  Rng rng(seed);
  for (uint32_t y = 0; y < fmt.height; ++y) {
    for (uint32_t x = 0; x < fmt.width; ++x) {
      f.set_pixel(x, y, static_cast<uint32_t>(rng.next()));
    }
  }
  return f;
}
} // namespace

TEST_CASE("pack/unpack round-trips every format") {
  for (auto pf : {PixelFormat::Raw8, PixelFormat::Raw10, PixelFormat::Raw12,
                  PixelFormat::Rgb888, PixelFormat::Yuv422_8}) {
    CAPTURE(to_string(pf));
    const FrameFormat fmt{16, 3, pf};
    const Frame a = random_frame(fmt, 7);
    Frame b(fmt);
    std::vector<uint8_t> buf(payload_size(pf, fmt.width));
    for (uint32_t y = 0; y < fmt.height; ++y) {
      pack_line(a, y, buf);
      unpack_line(buf, b, y);
    }
    CHECK_FALSE(compare_frames(a, b));
  }
}

TEST_CASE("RAW10 packing matches the spec layout") {
  Frame f({4, 1, PixelFormat::Raw10});
  // P0=0x3FF P1=0x001 P2=0x2AA P3=0x155
  f.set_pixel(0, 0, 0x3FF);
  f.set_pixel(1, 0, 0x001);
  f.set_pixel(2, 0, 0x2AA);
  f.set_pixel(3, 0, 0x155);
  std::vector<uint8_t> out(5);
  pack_line(f, 0, out);
  CHECK(out[0] == 0xFF);                           // P0[9:2]
  CHECK(out[1] == 0x00);                           // P1[9:2]
  CHECK(out[2] == 0xAA);                           // P2[9:2]
  CHECK(out[3] == 0x55);                           // P3[9:2]
  CHECK(out[4] == (1 << 6 | 2 << 4 | 1 << 2 | 3)); // {P3,P2,P1,P0}[1:0]
}

TEST_CASE("RAW12 and RGB888 byte order") {
  Frame r({2, 1, PixelFormat::Raw12});
  r.set_pixel(0, 0, 0xABC);
  r.set_pixel(1, 0, 0x123);
  std::vector<uint8_t> o12(3);
  pack_line(r, 0, o12);
  CHECK(o12 == std::vector<uint8_t>{0xAB, 0x12, 0x3C});

  Frame c({1, 1, PixelFormat::Rgb888});
  c.set_pixel(0, 0, 0x112233); // {R=0x11, B=0x22, G=0x33}
  std::vector<uint8_t> o24(3);
  pack_line(c, 0, o24);
  CHECK(o24 == std::vector<uint8_t>{0x22, 0x33, 0x11}); // B, G, R
}

TEST_CASE("AXIS pixel packing (UG934)") {
  Frame y({2, 1, PixelFormat::Yuv422_8});
  auto b = y.bytes();
  b[0] = 0x10;
  b[1] = 0x20;
  b[2] = 0x30;
  b[3] = 0x40;                    // U0 Y0 V0 Y1
  CHECK(y.pixel(0, 0) == 0x1020); // {Cb, Y0}
  CHECK(y.pixel(1, 0) == 0x3040); // {Cr, Y1}

  Frame c({1, 1, PixelFormat::Rgb888});
  auto cb = c.bytes();
  cb[0] = 0xAA;
  cb[1] = 0xBB;
  cb[2] = 0xCC;                     // R G B
  CHECK(c.pixel(0, 0) == 0xAACCBB); // {R, B, G}
}

TEST_CASE("read_row/write_row agree with pixel/set_pixel") {
  for (auto pf : {PixelFormat::Raw8, PixelFormat::Raw10, PixelFormat::Raw12,
                  PixelFormat::Rgb888, PixelFormat::Yuv422_8}) {
    CAPTURE(to_string(pf));
    const FrameFormat fmt{12, 2, pf};
    const Frame a = random_frame(fmt, 3);
    std::vector<uint32_t> px(fmt.width);
    a.read_row(1, px.data());
    for (uint32_t x = 0; x < fmt.width; ++x) {
      CHECK(px[x] == a.pixel(x, 1));
    }
    Frame b(fmt);
    for (uint32_t y = 0; y < fmt.height; ++y) {
      a.read_row(y, px.data());
      b.write_row(y, px.data());
    }
    CHECK_FALSE(compare_frames(a, b));
  }
}
