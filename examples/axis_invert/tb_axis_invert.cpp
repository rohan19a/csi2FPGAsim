// AXI4-Stream video example: frames -> axis_video_invert -> frames.
//
// Env:
//   CSI2SIM_VIDEO=<file>   use a real clip (scaled to 320x180) for the "video"
//   test CSI2SIM_OUT=<file>     write the DUT output of the "video" test (e.g.
//   out.mp4) CSI2SIM_TRACE=<file>   FST trace (needs
//   -DCSI2SIM_EXAMPLES_TRACE=ON)

#include "Vaxis_video_invert.h"

#include "csi2sim/csi2sim.hpp"
#include "csi2sim/sim/axis_video.hpp"

#include <doctest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <unistd.h>

using namespace csi2sim;
using Dut = Vaxis_video_invert;

namespace {

std::vector<Frame> collect(io::FrameSource &src) {
  std::vector<Frame> v;
  Frame f;
  while (src.next(f)) {
    v.push_back(f);
  }
  return v;
}

Frame inverted(const Frame &in) {
  Frame out = in;
  const auto &f = in.format();
  for (uint32_t y = 0; y < f.height; ++y) {
    for (uint32_t x = 0; x < f.width; ++x) {
      out.set_pixel(x, y, in.pixel(x, y) ^ 0xFFFF);
    }
  }
  return out;
}

struct RunResult {
  std::vector<Frame> frames;
  video::AssemblerStats stats;
  uint64_t cycles = 0;
};

/// Stream `input` through the DUT and collect the output frames.
RunResult run(const std::vector<Frame> &input, bool invert,
              video::AxisVideoConfig in_cfg, video::AxisVideoConfig out_cfg) {
  io::MemorySource src(input);
  sim::Sim<Dut> s;
  Dut &d = s.dut();
  sim::AxisVideoSource tx(src,
                          sim::axis_ports(d.s_axis_tdata, d.s_axis_tvalid,
                                          d.s_axis_tready, d.s_axis_tuser,
                                          d.s_axis_tlast),
                          in_cfg);
  sim::AxisVideoSink rx(sim::axis_ports(d.m_axis_tdata, d.m_axis_tvalid,
                                        d.m_axis_tready, d.m_axis_tuser,
                                        d.m_axis_tlast),
                        src.format(), out_cfg);
  s.add(tx);
  s.add(rx);

  d.invert_en = invert;
  s.reset(d.aresetn, /*active_low=*/true);

  const size_t beats =
      input.size() * input[0].format().width * input[0].format().height;
  const bool finished = s.run_until(
      [&] { return rx.frames_ready() == input.size(); }, 20 * beats + 10000);
  CHECK_MESSAGE(finished, "timeout: got " << rx.frames_ready() << "/"
                                          << input.size() << " frames");

  RunResult r;
  r.cycles = s.cycle();
  r.stats = rx.stats();
  Frame f;
  while (rx.pop_frame(f)) {
    r.frames.push_back(f);
  }
  return r;
}

void check_frames(const std::vector<Frame> &expected, const RunResult &r) {
  CHECK(r.stats.errors() == 0);
  REQUIRE(r.frames.size() == expected.size());
  for (size_t i = 0; i < expected.size(); ++i) {
    const FrameDiff d = compare_frames(expected[i], r.frames[i]);
    CHECK_MESSAGE(!d, "frame " << i << ": " << d.mismatches
                               << " mismatches, first at (" << d.first_x << ","
                               << d.first_y << ") expected 0x" << std::hex
                               << d.expected << " got 0x" << d.actual);
  }
}

std::vector<Frame> pattern(uint32_t w, uint32_t h, uint32_t n,
                           io::Pattern p = io::Pattern::Random) {
  io::PatternSource src({w, h, PixelFormat::Yuv422_8}, p, n, 1234);
  return collect(src);
}

} // namespace

TEST_CASE("passthrough at full rate") {
  const auto in = pattern(64, 16, 3);
  const auto r = run(in, false, {}, {});
  check_frames(in, r);
}

TEST_CASE("invert with random stalls on both sides") {
  const auto in = pattern(64, 16, 4);
  std::vector<Frame> expected;
  expected.reserve(in.size());
  for (const auto &f : in) {
    expected.push_back(inverted(f));
  }
  const auto r =
      run(in, true,
          {.h_blank = 3, .v_blank = 20, .valid_probability = 0.7, .seed = 5},
          {.valid_probability = 0.6, .seed = 6});
  check_frames(expected, r);
}

TEST_CASE("real video") {
  std::vector<Frame> in;
  const char *clip = std::getenv("CSI2SIM_VIDEO");
  std::string tmp;
  if (!clip) {
    // Fixed command line, no user input: the shell is only used for
    // redirection. NOLINTNEXTLINE(bugprone-command-processor)
    if (std::system("ffmpeg -version >/dev/null 2>&1") != 0) {
      MESSAGE("ffmpeg not found; skipping");
      return;
    }
    tmp = (std::filesystem::temp_directory_path() /
           ("csi2sim_clip_" + std::to_string(::getpid()) + ".mp4"))
              .string();
    const std::string cmd =
        "ffmpeg -loglevel error -y -f lavfi -i "
        "testsrc2=size=320x180:rate=30 -frames:v 15 -pix_fmt yuv420p " +
        tmp;
    // Fixed command line; tmp is a path this test generated itself.
    // NOLINTNEXTLINE(bugprone-command-processor)
    REQUIRE(std::system(cmd.c_str()) == 0);
    clip = tmp.c_str();
  }
  {
    io::FfmpegSource src(clip, {320, 180, PixelFormat::Yuv422_8},
                         {.max_frames = 30});
    in = collect(src);
  }
  if (!tmp.empty()) {
    std::filesystem::remove(tmp);
  }
  REQUIRE(!in.empty());

  std::vector<Frame> expected;
  expected.reserve(in.size());
  for (const auto &f : in) {
    expected.push_back(inverted(f));
  }
  const auto r = run(in, true, {.h_blank = 16, .v_blank = 200},
                     {.valid_probability = 0.9});
  check_frames(expected, r);

  if (const char *out = std::getenv("CSI2SIM_OUT")) {
    io::FfmpegSink sink(out, in[0].format(), 30);
    for (const auto &f : r.frames) {
      sink.write(f);
    }
    sink.close();
    // doctest prints char* as a pointer
    MESSAGE("wrote " << r.frames.size() << " frames to " << std::string(out));
  }
}

TEST_CASE("benchmark") {
  using Clock = std::chrono::steady_clock;

  // 1) Testbench overhead alone: source wired straight to sink through plain
  // variables.
  {
    SData data = 0;
    CData valid = 0, ready = 0, user = 0, last = 0;
    const FrameFormat fmt{1920, 1080, PixelFormat::Yuv422_8};
    // generated up front
    io::MemorySource src(pattern(1920, 1080, 3, io::Pattern::Ramp));
    sim::AxisVideoSource tx(src,
                            sim::axis_ports(data, valid, ready, user, last));
    sim::AxisVideoSink rx(sim::axis_ports(data, valid, ready, user, last), fmt);
    uint64_t cycles = 0;
    const auto t0 = Clock::now();
    while (rx.frames_ready() < 3) {
      tx.drive();
      rx.drive();
      tx.sample();
      rx.sample();
      ++cycles;
    }
    const double s = std::chrono::duration<double>(Clock::now() - t0).count();
    CHECK(rx.stats().errors() == 0);
    std::printf("[bench] testbench only:  %.1f M cycles/s  (%.2f ns/cycle)\n",
                static_cast<double>(cycles) / s / 1e6,
                s / static_cast<double>(cycles) * 1e9);
  }

  // 2) Full simulation: 1080p YUV422, 1 pixel/clock, no trace.
  {
    const auto in = pattern(1920, 1080, 3, io::Pattern::Ramp);
    const auto t0 = Clock::now();
    const auto r = run(in, true, {}, {});
    const double s = std::chrono::duration<double>(Clock::now() - t0).count();
    CHECK(r.stats.errors() == 0);
    CHECK(r.frames.size() == 3);
    std::printf("[bench] Verilator + tb:  %.1f M cycles/s  "
                "(%llu cycles, %.3f s, %.0f ms per 1080p frame)\n",
                static_cast<double>(r.cycles) / s / 1e6,
                static_cast<unsigned long long>(r.cycles), s, s / 3 * 1e3);
  }
}
