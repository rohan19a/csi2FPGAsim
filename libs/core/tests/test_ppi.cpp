#include "csi2sim/phy/ppi.hpp"

#include <doctest.h>

#include <vector>

using namespace csi2sim;
using namespace csi2sim::phy;

namespace {

std::vector<Frame> collect(io::FrameSource &&src) {
  std::vector<Frame> v;
  Frame f;
  while (src.next(f)) {
    v.push_back(f);
  }
  return v;
}

} // namespace

TEST_CASE("PPI transmitter -> receiver round-trip for 1-4 lanes, with skew") {
  const FrameFormat fmt{40, 5, PixelFormat::Raw10};
  const auto expected =
      collect(io::PatternSource(fmt, io::Pattern::Random, 2, 11));

  for (uint8_t lanes = 1; lanes <= 4; ++lanes) {
    for (bool skew : {false, true}) {
      CAPTURE(int(lanes));
      CAPTURE(skew);
      PpiConfig cfg{.lanes = lanes, .lp_gap_cycles = 3, .frame_gap_cycles = 7};
      if (skew) {
        cfg.lane_skew = {0, 3, 1, 5};
      }

      io::PatternSource src(fmt, io::Pattern::Random, 2, 11);
      csi2::Encoder enc({.line_sync_packets = true});
      csi2::Decoder dec(fmt);
      PpiTransmitter tx(src, enc, cfg);
      PpiReceiver rx(dec, lanes);
      uint64_t cycles = 0;
      while (!tx.done() && cycles < 100000) {
        rx.push(tx.next());
        ++cycles;
      }
      rx.push({}); // flush (transmitter ends idle anyway)

      CHECK(rx.stats().lane_errors == 0);
      CHECK(dec.stats().errors() == 0);
      CHECK(tx.frames_sent() == 2);
      CHECK(rx.stats().bursts == tx.bursts_sent());
      Frame f;
      for (int i = 0; i < 2; ++i) {
        REQUIRE(dec.pop_frame(f));
        CHECK_FALSE(compare_frames(expected[i], f));
      }
    }
  }
}

TEST_CASE("PPI lane timing of a single short packet (2 lanes)") {
  io::PatternSource src({4, 1, PixelFormat::Raw8}, io::Pattern::Ramp, 1);
  csi2::Encoder enc({.frame_numbers = false});
  PpiTransmitter tx(src, enc,
                    {.lanes = 2, .lp_gap_cycles = 2, .frame_gap_cycles = 0});

  uint8_t fs[4];
  csi2::write_header({0, csi2::DataType::FrameStart, 0}, fs);

  const PpiCycle c0 = tx.next(); // lead
  CHECK(c0 == PpiCycle{0, 0b00, 0b11, 0b00});
  const PpiCycle c1 = tx.next(); // bytes 0,1 with sync
  CHECK(c1 ==
        PpiCycle{uint32_t{fs[0]} | uint32_t{fs[1]} << 8, 0b11, 0b11, 0b11});
  const PpiCycle c2 = tx.next(); // bytes 2,3
  CHECK(c2 ==
        PpiCycle{uint32_t{fs[2]} | uint32_t{fs[3]} << 8, 0b11, 0b11, 0b00});
  const PpiCycle c3 = tx.next(); // trail
  CHECK(c3 == PpiCycle{0, 0, 0b11, 0});
  CHECK(tx.next() == PpiCycle{}); // LP gap
  CHECK(tx.next() == PpiCycle{});
  CHECK(tx.next().active == 0b11); // next burst lead
}

TEST_CASE("uneven lane lengths: 3 lanes, 4-byte packet") {
  io::PatternSource src({4, 1, PixelFormat::Raw8}, io::Pattern::Ramp, 1);
  csi2::Encoder enc;
  PpiTransmitter tx(src, enc,
                    {.lanes = 3, .lp_gap_cycles = 1, .frame_gap_cycles = 0});
  tx.next();                       // lead
  CHECK(tx.next().valid == 0b111); // bytes 0,1,2
  const auto c = tx.next();        // byte 3 on lane 0; lanes 1,2 in trail
  CHECK(c.valid == 0b001);
  CHECK(c.active == 0b111);
  const auto t = tx.next(); // lane 0 trail only
  CHECK(t.active == 0b001);
  CHECK(t.valid == 0);
}

TEST_CASE("receiver flags corrupted lane structure") {
  csi2::Decoder dec({4, 1, PixelFormat::Raw8});
  PpiReceiver rx(dec, 2);
  rx.push({0x0000, 0b11, 0b11, 0b01}); // lane 1 missing sync
  rx.push({});
  CHECK(rx.stats().lane_errors == 1);
}
