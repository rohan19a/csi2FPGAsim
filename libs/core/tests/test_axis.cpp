#include "csi2sim/video/axis_video.hpp"

#include <doctest.h>

#include <vector>

using namespace csi2sim;
using namespace csi2sim::video;

namespace {

/// Cycle loop with a random-ready sink, checking the AXI hold rule on the
/// source side.
struct Loop {
  AssemblerStats stats;
  std::vector<Frame> frames;
  uint64_t cycles = 0;
};

Loop run(io::FrameSource &src, AxisVideoConfig cfg, double ready_p,
         uint64_t max_cycles = 1'000'000) {
  BeatGenerator gen(src, cfg);
  FrameAssembler as(src.format(), cfg);
  Rng rng(99);
  const Bernoulli ready(ready_p);
  AxisBeat b, prev;
  bool stalled = false;
  Loop l;
  for (; l.cycles < max_cycles && !gen.done(); ++l.cycles) {
    const bool valid = gen.next(b);
    if (stalled) {
      REQUIRE(valid);     // tvalid must not drop while stalled
      REQUIRE(b == prev); // payload must not change while stalled
    }
    const bool rdy = ready(rng);
    if (valid && rdy) {
      gen.accept();
      as.push(b);
    }
    stalled = valid && !rdy;
    prev = b;
  }
  l.stats = as.stats();
  Frame f;
  while (as.pop_frame(f)) {
    l.frames.push_back(f);
  }
  return l;
}

std::vector<Frame> collect(io::FrameSource &&src) {
  std::vector<Frame> v;
  Frame f;
  while (src.next(f)) {
    v.push_back(f);
  }
  return v;
}

} // namespace

TEST_CASE(
    "BeatGenerator -> FrameAssembler round-trip with stalls on both sides") {
  struct Case {
    PixelFormat pf;
    uint8_t ppc;
  };
  for (auto [pf, ppc] :
       {Case{PixelFormat::Yuv422_8, 1}, Case{PixelFormat::Yuv422_8, 4},
        Case{PixelFormat::Rgb888, 2}, Case{PixelFormat::Raw10, 4},
        Case{PixelFormat::Raw12, 2}, Case{PixelFormat::Raw8, 8}}) {
    CAPTURE(to_string(pf));
    CAPTURE(int(ppc));
    const FrameFormat fmt{32, 6, pf};
    const auto expected =
        collect(io::PatternSource(fmt, io::Pattern::Random, 3, 5));
    io::PatternSource src(fmt, io::Pattern::Random, 3, 5);
    const auto l = run(src,
                       {.ppc = ppc,
                        .h_blank = 2,
                        .v_blank = 5,
                        .valid_probability = 0.6,
                        .seed = 3},
                       0.5);
    CHECK(l.stats.errors() == 0);
    REQUIRE(l.frames.size() == 3);
    for (int i = 0; i < 3; ++i) {
      CHECK_FALSE(compare_frames(expected[i], l.frames[i]));
    }
  }
}

TEST_CASE("full-rate stream takes exactly beats + blanking cycles") {
  io::PatternSource src({8, 2, PixelFormat::Raw8}, io::Pattern::Ramp, 1);
  const auto l = run(src, {.ppc = 1, .h_blank = 3, .v_blank = 10}, 1.0);
  // 16 beats + 2 lines * 3 + 10 v_blank, plus one cycle discovering the source
  // is empty
  CHECK(l.cycles == 16 + 6 + 10 + 1);
  CHECK(l.frames.size() == 1);
}

TEST_CASE("beat layout: tuser on first beat, tlast per line, pixel 0 in LSBs") {
  io::PatternSource src({4, 2, PixelFormat::Raw8}, io::Pattern::Ramp, 1);
  BeatGenerator gen(src, {.ppc = 2});
  std::vector<AxisBeat> beats;
  AxisBeat b;
  while (!gen.done()) {
    if (gen.next(b)) {
      beats.push_back(b);
      gen.accept();
    }
  }
  REQUIRE(beats.size() == 4);
  CHECK(beats[0].user);
  CHECK_FALSE(beats[1].user);
  CHECK(beats[1].last);
  CHECK_FALSE(beats[2].last);
  CHECK(beats[3].last);
  // Ramp: pixel(x,y) = x + 3y (frame 0), masked to 8 bits; 8-bit stride
  CHECK(beats[0].data == (0 | 1 << 8));
  CHECK(beats[3].data == ((2 + 3) | (3 + 3) << 8));
}

TEST_CASE("FrameAssembler error accounting") {
  const FrameFormat fmt{4, 2, PixelFormat::Raw8};
  const AxisVideoConfig cfg{.ppc = 1};

  SUBCASE("beats before tuser are dropped") {
    FrameAssembler a(fmt, cfg);
    a.push({1, false, false});
    a.push({2, false, true});
    CHECK(a.stats().missing_sof == 2);
    CHECK(a.frames_ready() == 0);
  }
  SUBCASE("early and late tlast resynchronise") {
    FrameAssembler a(fmt, cfg);
    a.push({0, true, false});
    a.push({1, false, true}); // early: 2 of 4
    a.push({0, false, false});
    a.push({1, false, false});
    a.push({2, false, false});
    a.push({3, false, false}); // full, no tlast -> late
    a.push({9, false, true});  // extra beat ignored, ends line
    CHECK(a.stats().early_eol == 1);
    CHECK(a.stats().late_eol == 1);
    REQUIRE(a.frames_ready() == 1);
    Frame f;
    a.pop_frame(f);
    CHECK(f.pixel(3, 1) == 3);
  }
  SUBCASE("tuser mid-frame truncates and restarts") {
    FrameAssembler a(fmt, cfg);
    a.push({0, true, false});
    a.push({0, true, false});
    CHECK(a.stats().truncated_frames == 1);
  }
}
