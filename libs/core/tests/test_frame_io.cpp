#include "csi2sim/error.hpp"
#include "csi2sim/io/frame_io.hpp"

#include <doctest.h>

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <unistd.h>

using namespace csi2sim;
using namespace csi2sim::io;
namespace fs = std::filesystem;

namespace {

struct TempDir {
  fs::path path = fs::temp_directory_path() /
                  ("csi2sim_test_" + std::to_string(::getpid()));
  TempDir() { fs::create_directories(path); }
  ~TempDir() {
    std::error_code ec;
    fs::remove_all(path, ec);
  }
  std::string operator/(const char *name) const {
    return (path / name).string();
  }
};

bool have_ffmpeg() {
  // Fixed command line, no user input: the shell is only used for redirection.
  // NOLINTNEXTLINE(bugprone-command-processor)
  return std::system("ffmpeg -version >/dev/null 2>&1") == 0;
}

double mean_abs_luma_diff(const Frame &a, const Frame &b) {
  double sum = 0;
  const auto &f = a.format();
  for (uint32_t y = 0; y < f.height; ++y) {
    for (uint32_t x = 0; x < f.width; ++x) {
      sum += std::abs(static_cast<int>(a.pixel(x, y) & 0xFF) -
                      static_cast<int>(b.pixel(x, y) & 0xFF));
    }
  }
  return sum / (static_cast<double>(f.width) * f.height);
}

} // namespace

TEST_CASE("PatternSource is deterministic and yields the requested count") {
  for (auto p :
       {Pattern::ColorBars, Pattern::Ramp, Pattern::Checker, Pattern::Random}) {
    PatternSource a({64, 8, PixelFormat::Rgb888}, p, 3, 9),
        b({64, 8, PixelFormat::Rgb888}, p, 3, 9);
    Frame fa, fb;
    int n = 0;
    while (a.next(fa)) {
      REQUIRE(b.next(fb));
      CHECK_FALSE(compare_frames(fa, fb));
      ++n;
    }
    CHECK(n == 3);
    CHECK_FALSE(b.next(fb));
  }
}

TEST_CASE("RawFile sink -> source round-trip") {
  const TempDir tmp;
  const FrameFormat fmt{32, 4, PixelFormat::Raw10};
  PatternSource src(fmt, Pattern::Random, 4);
  std::vector<Frame> written;
  {
    RawFileSink sink(tmp / "x.raw");
    Frame f;
    while (src.next(f)) {
      sink.write(f);
      written.push_back(f);
    }
    sink.close();
  }
  CHECK(fs::file_size(tmp / "x.raw") == 4 * fmt.frame_bytes());

  RawFileSource in(tmp / "x.raw", fmt, 3); // max_frames honoured
  Frame f;
  for (int i = 0; i < 3; ++i) {
    REQUIRE(in.next(f));
    CHECK_FALSE(compare_frames(written[i], f));
  }
  CHECK_FALSE(in.next(f));
}

TEST_CASE("ffmpeg sink -> probe -> source round-trip" *
          doctest::skip(!have_ffmpeg())) {
  const TempDir tmp;
  const FrameFormat fmt{160, 96, PixelFormat::Yuv422_8};
  PatternSource src(fmt, Pattern::ColorBars, 5);
  std::vector<Frame> written;
  {
    FfmpegSink sink(tmp / "bars.mp4", fmt, 25);
    Frame f;
    while (src.next(f)) {
      sink.write(f);
      written.push_back(f);
    }
  } // destructor closes and waits

  const VideoInfo info = probe_video(tmp / "bars.mp4");
  CHECK(info.width == 160);
  CHECK(info.height == 96);
  CHECK(info.fps == doctest::Approx(25));

  SUBCASE("native size, all frames, close to the original") {
    FfmpegSource in(tmp / "bars.mp4", {0, 0, PixelFormat::Yuv422_8});
    CHECK(in.format() == fmt);
    Frame f;
    int n = 0;
    while (in.next(f)) {
      CHECK(mean_abs_luma_diff(written[n], f) < 3.0); // lossy H.264 + 4:2:0
      ++n;
    }
    CHECK(n == 5);
  }
  SUBCASE("scaled, limited frame count, other format") {
    FfmpegSource in(tmp / "bars.mp4", {80, 48, PixelFormat::Raw10},
                    {.max_frames = 2});
    Frame f;
    int n = 0;
    while (in.next(f)) {
      ++n;
    }
    CHECK(n == 2);
    CHECK(f.format().width == 80);
  }
  SUBCASE("abandoning a source mid-stream is clean") {
    FfmpegSource in(tmp / "bars.mp4", {0, 0, PixelFormat::Rgb888});
    Frame f;
    CHECK(in.next(f));
  }
}

TEST_CASE("ffmpeg errors surface as csi2sim::Error" *
          doctest::skip(!have_ffmpeg())) {
  CHECK_THROWS_AS(probe_video("/nonexistent/clip.mp4"), Error);
  FfmpegSource in("/nonexistent/clip.mp4", {64, 64, PixelFormat::Raw8});
  Frame f;
  CHECK_THROWS_AS(in.next(f), Error);
}
