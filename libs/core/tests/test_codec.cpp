#include "csi2sim/csi2/decoder.hpp"
#include "csi2sim/csi2/encoder.hpp"
#include "csi2sim/rng.hpp"

#include <doctest.h>

#include <vector>

using namespace csi2sim;
using namespace csi2sim::csi2;

namespace {

std::vector<Frame> make_frames(FrameFormat fmt, int n) {
  std::vector<Frame> v;
  Rng rng(42);
  for (int i = 0; i < n; ++i) {
    Frame f(fmt);
    for (auto &b : f.bytes()) {
      b = static_cast<uint8_t>(rng.next());
    }
    // Re-store through set_pixel so RAW10/12 padding bits are canonical.
    for (uint32_t y = 0; y < fmt.height; ++y) {
      for (uint32_t x = 0; x < fmt.width; ++x) {
        f.set_pixel(x, y, f.pixel(x, y));
      }
    }
    v.push_back(std::move(f));
  }
  return v;
}

struct Result {
  DecoderStats stats;
  std::vector<Frame> frames;
};

Result run(const std::vector<Frame> &in, EncoderConfig cfg,
           std::vector<Fault> faults = {}) {
  Encoder enc(cfg, std::move(faults));
  Decoder dec(in.front().format(), cfg.vc);
  EncodedFrame ef;
  for (const auto &f : in) {
    enc.encode(f, ef);
    for (size_t i = 0; i < ef.packets.size(); ++i) {
      dec.push_burst(ef.packet(i));
    }
  }
  Result r{dec.stats(), {}};
  Frame f;
  while (dec.pop_frame(f)) {
    r.frames.push_back(f);
  }
  return r;
}

} // namespace

TEST_CASE(
    "encoder -> decoder round-trip, all formats, with and without line sync") {
  for (auto pf : {PixelFormat::Raw8, PixelFormat::Raw10, PixelFormat::Raw12,
                  PixelFormat::Rgb888, PixelFormat::Yuv422_8}) {
    for (bool ls : {false, true}) {
      CAPTURE(to_string(pf));
      CAPTURE(ls);
      const auto in = make_frames({32, 6, pf}, 3);
      const auto r = run(in, {.vc = 1, .line_sync_packets = ls});
      CHECK(r.stats.errors() == 0);
      CHECK(r.stats.ecc_corrected == 0);
      REQUIRE(r.frames.size() == 3);
      for (int i = 0; i < 3; ++i) {
        CHECK_FALSE(compare_frames(in[i], r.frames[i]));
      }
    }
  }
}

TEST_CASE("packets on another virtual channel are ignored") {
  const auto in = make_frames({8, 2, PixelFormat::Raw8}, 1);
  Encoder enc({.vc = 2});
  Decoder dec(in[0].format(), 0);
  EncodedFrame ef;
  enc.encode(in[0], ef);
  for (size_t i = 0; i < ef.packets.size(); ++i) {
    dec.push_burst(ef.packet(i));
  }
  CHECK(dec.stats().frames == 0);
  CHECK(dec.stats().errors() == 0);
}

TEST_CASE("frame numbers count 1..65535 and FS/FE agree") {
  Encoder enc;
  const Frame f({4, 1, PixelFormat::Raw8});
  EncodedFrame ef;
  enc.encode(f, ef);
  auto fs = read_header(ef.packet(0).data()).header;
  CHECK(fs.dt == DataType::FrameStart);
  CHECK(fs.wc == 1);
  enc.encode(f, ef);
  CHECK(read_header(ef.packet(0).data()).header.wc == 2);
  CHECK(read_header(ef.packet(ef.packets.size() - 1).data()).header.wc == 2);
}

TEST_CASE("each fault kind produces exactly its expected error") {
  const FrameFormat fmt{16, 8, PixelFormat::Yuv422_8};
  const auto in = make_frames(fmt, 3);

  SUBCASE("single header bit flip is corrected") {
    auto r =
        run(in, {}, {{1, PacketSelect::Line, 3, FaultKind::FlipHeaderBit, 13}});
    CHECK(r.stats.ecc_corrected == 1);
    CHECK(r.stats.errors() == 0);
    REQUIRE(r.frames.size() == 3);
    CHECK_FALSE(compare_frames(in[1], r.frames[1]));
  }
  SUBCASE("ECC bit flip is corrected") {
    auto r =
        run(in, {},
            {{0, PacketSelect::FrameStart, 0, FaultKind::FlipHeaderBit, 27}});
    CHECK(r.stats.ecc_corrected == 1);
    CHECK(r.stats.errors() == 0);
  }
  SUBCASE("double header bit flip is uncorrectable and loses the line") {
    auto r = run(in, {},
                 {{1, PacketSelect::Line, 3, FaultKind::FlipHeaderTwoBits, 9}});
    CHECK(r.stats.ecc_uncorrectable == 1);
    CHECK(r.stats.line_count_errors == 1);
    CHECK(r.stats.errors() == 2);
    CHECK(r.frames.size() == 3);
  }
  SUBCASE("payload flip is a CRC error, line still delivered") {
    auto r = run(in, {},
                 {{2, PacketSelect::Line, 7, FaultKind::FlipPayloadByte, 5}});
    CHECK(r.stats.crc_errors == 1);
    CHECK(r.stats.errors() == 1);
    REQUIRE(r.frames.size() == 3);
    const auto d = compare_frames(in[2], r.frames[2]);
    CHECK(d.mismatches == 1);
    CHECK(d.first_y == 7);
  }
  SUBCASE("truncated payload") {
    auto r = run(in, {},
                 {{0, PacketSelect::Line, 0, FaultKind::TruncatePayload, 4}});
    CHECK(r.stats.truncated_packets == 1);
    CHECK(r.stats.line_count_errors == 1);
    CHECK(r.stats.errors() == 2);
  }
  SUBCASE("dropped FE") {
    auto r =
        run(in, {}, {{0, PacketSelect::FrameEnd, 0, FaultKind::DropPacket, 0}});
    CHECK(r.stats.fs_without_fe == 1);
    CHECK(r.stats.errors() == 1);
    CHECK(r.frames.size() == 2);
  }
  SUBCASE("dropped FS") {
    auto r = run(in, {},
                 {{1, PacketSelect::FrameStart, 0, FaultKind::DropPacket, 0}});
    CHECK(r.stats.fe_without_fs == 1);
    // lines arrived outside a frame
    CHECK(r.stats.line_count_errors == fmt.height);
    CHECK(r.frames.size() == 2);
  }
}
