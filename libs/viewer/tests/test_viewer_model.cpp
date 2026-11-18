// Viewer model (DESIGN §15.8): pure C++, no SDL or Verilator.

#include "csi2sim/csi2sim.hpp"
#include "csi2sim/viewer/board.hpp"
#include "csi2sim/viewer/image.hpp"
#include "csi2sim/viewer/pipeline.hpp"

#include <doctest.h>

#include <memory>
#include <vector>

using namespace csi2sim;
using namespace csi2sim::viewer;

namespace {

csi2::EncodedFrame encode_one(FrameFormat fmt) {
  io::PatternSource src(fmt, io::Pattern::Random, 1, 3);
  Frame f;
  REQUIRE(src.next(f));
  csi2::Encoder enc({.line_sync_packets = true});
  csi2::EncodedFrame ef;
  enc.encode(f, ef);
  return ef;
}

} // namespace

TEST_CASE("inspect_packet: short, long, ECC-corrected, CRC-bad, truncated") {
  const FrameFormat fmt{8, 2, PixelFormat::Raw10};
  const auto ef = encode_one(fmt);

  const PacketInfo fs = inspect_packet(ef.packet(0), 42);
  CHECK(fs.cycle == 42);
  CHECK(fs.header.dt == csi2::DataType::FrameStart);
  CHECK_FALSE(fs.long_packet);
  CHECK(fs.ecc == csi2::EccResult::Ok);

  // FS, LS, line 0, ...
  std::vector<uint8_t> line(ef.packet(2).begin(), ef.packet(2).end());
  PacketInfo p = inspect_packet(line, 0);
  CHECK(p.header.dt == csi2::DataType::Raw10);
  CHECK(p.long_packet);
  CHECK(p.header.wc == 10);
  CHECK(p.crc_ok);
  CHECK_FALSE(p.truncated);
  CHECK(p.bytes == line.size());

  auto bad_crc = line;
  bad_crc[5] ^= 0x01;
  CHECK_FALSE(inspect_packet(bad_crc, 0).crc_ok);

  auto bad_hdr = line;
  bad_hdr[1] ^= 0x04; // one WC bit: corrected
  p = inspect_packet(bad_hdr, 0);
  CHECK(p.ecc == csi2::EccResult::Corrected);
  CHECK(p.header.wc == 10);
  CHECK(p.crc_ok);

  std::vector<uint8_t> cut(line.begin(), line.end() - 3);
  p = inspect_packet(cut, 0);
  CHECK(p.truncated);
  CHECK_FALSE(p.crc_ok);
  CHECK(inspect_packet(std::span<const uint8_t>(line.data(), 2), 0).truncated);
}

TEST_CASE("data_type_name") {
  CHECK(data_type_name(csi2::DataType::LineEnd) == "LE");
  CHECK(data_type_name(csi2::DataType::Yuv422_8) == "YUV422_8");
  // An unknown data type on purpose: it must still print.
  // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
  CHECK(data_type_name(static_cast<csi2::DataType>(0x31)) == "0x31");
}

TEST_CASE("LivePainter paints what FrameAssembler assembles, line by line") {
  for (uint8_t ppc : {1, 2, 4}) {
    CAPTURE(int(ppc));
    const FrameFormat fmt{16, 5, PixelFormat::Yuv422_8};
    const video::AxisVideoConfig cfg{
        .ppc = ppc, .h_blank = 1, .valid_probability = 0.7};
    io::PatternSource src(fmt, io::Pattern::Random, 2, 9);
    video::BeatGenerator gen(src, cfg);
    video::FrameAssembler as(fmt, cfg);
    LivePainter paint(fmt, cfg);
    CHECK(paint.line() == 0);
    uint64_t last_version = paint.version();
    Frame f;
    int frames = 0;
    while (!gen.done()) {
      video::AxisBeat b;
      if (!gen.next(b)) {
        continue;
      }
      gen.accept();
      as.push(b);
      paint.push(b);
      CHECK(paint.version() > last_version);
      last_version = paint.version();
      if (as.pop_frame(f)) {
        ++frames;
        CHECK(paint.line() == fmt.height);
        CHECK_FALSE(compare_frames(f, paint.frame()));
      }
    }
    CHECK(frames == 2);
    CHECK(paint.frames_started() == 2);
  }
}

TEST_CASE("LivePainter ignores beats before the first tuser") {
  LivePainter p({4, 2, PixelFormat::Raw8}, {});
  p.push({0x55, false, false});
  CHECK(p.version() == 0);
  p.push({0x11, true, false});
  CHECK(p.frame().pixel(0, 0) == 0x11);
  CHECK(p.frames_started() == 1);
}

TEST_CASE("to_rgba reference values") {
  std::vector<uint8_t> o;

  Frame y({2, 1, PixelFormat::Yuv422_8});
  auto b = y.bytes();
  b[0] = 128, b[1] = 235, b[2] = 128, b[3] = 16; // U Y0 V Y1: white, black
  to_rgba(y, o);
  REQUIRE(o.size() == 8);
  CHECK(o == std::vector<uint8_t>{255, 255, 255, 255, 0, 0, 0, 255});

  Frame r({4, 1, PixelFormat::Raw10});
  r.set_pixel(0, 0, 0x3FF);
  r.set_pixel(1, 0, 0x080);
  to_rgba(r, o);
  CHECK(o[0] == 255);
  CHECK(o[4] == 0x20);

  Frame c({1, 1, PixelFormat::Rgb888});
  c.bytes()[0] = 10, c.bytes()[1] = 20, c.bytes()[2] = 30;
  to_rgba(c, o);
  CHECK(o == std::vector<uint8_t>{10, 20, 30, 255});
}

TEST_CASE("RepeatSource loops by re-opening") {
  const FrameFormat fmt{4, 2, PixelFormat::Raw8};
  int opens = 0;
  auto open = [&] {
    ++opens;
    return std::make_unique<io::PatternSource>(fmt, io::Pattern::Ramp, 3);
  };
  Frame f;
  {
    RepeatSource once(open, false);
    int n = 0;
    while (once.next(f)) {
      ++n;
    }
    CHECK(n == 3);
    CHECK(once.loops() == 0);
  }
  RepeatSource loop(open, true);
  Frame first;
  REQUIRE(loop.next(first));
  for (int i = 1; i < 7; ++i) {
    REQUIRE(loop.next(f));
  }
  CHECK(loop.frames() == 7);
  CHECK(loop.loops() == 2);
  CHECK_FALSE(compare_frames(first, f)); // frame 7 = frame 1 of the third pass
  CHECK(opens == 4);
}

TEST_CASE("Board versions snapshots and controls") {
  Board board;
  Snapshot s;
  CHECK_FALSE(board.read_if_newer(s));
  board.publish([](Snapshot &x) { x.cycle = 7; });
  CHECK(board.read_if_newer(s));
  CHECK(s.cycle == 7);
  CHECK_FALSE(board.read_if_newer(s));

  const uint64_t g = board.controls().generation;
  board.update_controls([](Controls &c) { c.step_frames = 2; });
  CHECK(board.controls().generation == g + 1);
  CHECK(board.controls().step_frames == 2);
}

TEST_CASE("BeatGenerator::wants_frame is true exactly at frame boundaries") {
  const FrameFormat fmt{2, 1, PixelFormat::Raw8};
  io::PatternSource src(fmt, io::Pattern::Ramp, 2);
  video::BeatGenerator gen(src, {.v_blank = 2});
  CHECK(gen.wants_frame());
  video::AxisBeat b;
  REQUIRE(gen.next(b));
  CHECK_FALSE(gen.wants_frame()); // beat held
  gen.accept();
  CHECK_FALSE(gen.wants_frame()); // mid-frame
  REQUIRE(gen.next(b));
  gen.accept(); // end of frame 1: v_blank idle cycles first
  CHECK_FALSE(gen.wants_frame());
  CHECK_FALSE(gen.next(b));
  CHECK_FALSE(gen.next(b));
  CHECK(gen.wants_frame());
}

TEST_CASE("PpiReceiver burst observer sees every burst before decoding") {
  const FrameFormat fmt{8, 3, PixelFormat::Raw8};
  io::PatternSource src(fmt, io::Pattern::Random, 2);
  csi2::Encoder enc({.line_sync_packets = true});
  csi2::Decoder dec(fmt);
  phy::PpiTransmitter tx(
      src, enc, {.lanes = 3, .lp_gap_cycles = 2, .frame_gap_cycles = 5});
  phy::PpiReceiver rx(dec, 3);
  std::vector<PacketInfo> seen;
  rx.set_burst_observer([&](std::span<const uint8_t> b) {
    seen.push_back(inspect_packet(b, 0));
    CHECK(dec.stats().packets + 1 == seen.size()); // called before push_burst
  });
  while (!tx.done()) {
    rx.push(tx.next());
  }
  rx.push({});
  CHECK(seen.size() == tx.bursts_sent());
  CHECK(seen.front().header.dt == csi2::DataType::FrameStart);
  for (const auto &p : seen) {
    CHECK(p.crc_ok);
  }
}
