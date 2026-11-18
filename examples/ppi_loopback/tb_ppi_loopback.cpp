// PPI example: frames -> CSI-2 packets -> lanes -> ppi_loopback RTL -> lanes ->
// decoder. Built once per lane count (TB_LANES = RTL parameter LANES).

#include "Vppi_loopback.h"

#include "csi2sim/csi2sim.hpp"
#include "csi2sim/sim/ppi.hpp"

#include <doctest.h>

using namespace csi2sim;
using Dut = Vppi_loopback;

namespace {

std::vector<Frame> collect(io::FrameSource &&src) {
  std::vector<Frame> v;
  Frame f;
  while (src.next(f)) {
    v.push_back(f);
  }
  return v;
}

struct Result {
  csi2::DecoderStats dec;
  phy::PpiReceiverStats lanes;
  std::vector<Frame> frames;
};

Result run(const std::vector<Frame> &in, phy::PpiConfig cfg,
           csi2::EncoderConfig ecfg = {},
           std::vector<csi2::Fault> faults = {}) {
  io::MemorySource src(in);
  csi2::Encoder enc(ecfg, std::move(faults));
  csi2::Decoder dec(src.format(), ecfg.vc);

  sim::Sim<Dut> s;
  Dut &d = s.dut();
  sim::PpiSource tx(
      src, enc, sim::ppi_ports(d.rx_data, d.rx_valid, d.rx_active, d.rx_sync),
      cfg);
  sim::PpiSink rx(sim::ppi_ports(d.tx_data, d.tx_valid, d.tx_active, d.tx_sync),
                  dec, cfg.lanes);
  s.add(tx);
  s.add(rx);
  s.reset(d.rst, /*active_low=*/false);

  // Run until the source is exhausted, then let the pipeline drain.
  REQUIRE(s.run_until([&] { return tx.done(); }, 10'000'000));
  s.step(16);

  Result r{dec.stats(), rx.stats(), {}};
  Frame f;
  while (dec.pop_frame(f)) {
    r.frames.push_back(f);
  }
  return r;
}

} // namespace

TEST_CASE("frames survive the lane round-trip") {
  for (auto pf :
       {PixelFormat::Raw10, PixelFormat::Yuv422_8, PixelFormat::Rgb888}) {
    CAPTURE(to_string(pf));
    const auto in =
        collect(io::PatternSource({64, 12, pf}, io::Pattern::Random, 3, 77));
    const auto r =
        run(in, {.lanes = TB_LANES, .lp_gap_cycles = 4, .frame_gap_cycles = 50},
            {.line_sync_packets = true});
    CHECK(r.dec.errors() == 0);
    CHECK(r.lanes.lane_errors == 0);
    REQUIRE(r.frames.size() == in.size());
    for (size_t i = 0; i < in.size(); ++i) {
      CHECK_FALSE(compare_frames(in[i], r.frames[i]));
    }
  }
}

TEST_CASE("lane skew is undone by the receiver") {
  const auto in = collect(
      io::PatternSource({32, 4, PixelFormat::Raw8}, io::Pattern::Ramp, 2));
  const auto r = run(in, {.lanes = TB_LANES,
                          .lp_gap_cycles = 2,
                          .frame_gap_cycles = 10,
                          .lane_skew = {2, 0, 3, 1}});
  CHECK(r.dec.errors() == 0);
  CHECK(r.lanes.lane_errors == 0);
  CHECK(r.frames.size() == 2);
}

TEST_CASE("injected faults are reported through the RTL path") {
  const auto in = collect(
      io::PatternSource({32, 4, PixelFormat::Raw10}, io::Pattern::Random, 2));
  const auto r = run(
      in, {.lanes = TB_LANES, .lp_gap_cycles = 2, .frame_gap_cycles = 10}, {},
      {{0, csi2::PacketSelect::Line, 1, csi2::FaultKind::FlipPayloadByte, 3},
       {1, csi2::PacketSelect::Line, 2, csi2::FaultKind::FlipHeaderBit, 4}});
  CHECK(r.dec.crc_errors == 1);
  CHECK(r.dec.ecc_corrected == 1);
  CHECK(r.dec.errors() == 1);
  CHECK(r.frames.size() == 2);
}
