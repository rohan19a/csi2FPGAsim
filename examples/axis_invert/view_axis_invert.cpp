// Live viewer for axis_video_invert (DESIGN §15): camera → CSI-2 → RX → your
// RTL → output.
//
//   ./view_axis_invert                       scrolling colour bars
//   ./view_axis_invert clip.mp4 --lanes 4    a real clip over 4 lanes
//   ./view_axis_invert --help
//
// For your own RTL, copy this file and change the Traits: the DUT type, its two
// AXIS ports, its reset, and optionally knobs (GUI controls) and a reference
// model.

#include "Vaxis_video_invert.h"

#include "csi2sim/viewer/video_pipeline.hpp"
#include "csi2sim/viewer/viewer.hpp"

#include <cstdio>
#include <exception>
#include <memory>
#include <span>
#include <vector>

using namespace csi2sim;

namespace {

struct InvertTraits {
  using Dut = Vaxis_video_invert;
  static constexpr const char *kName = "axis_video_invert";

  static auto input(Dut &d) {
    return sim::axis_ports(d.s_axis_tdata, d.s_axis_tvalid, d.s_axis_tready,
                           d.s_axis_tuser, d.s_axis_tlast);
  }
  static auto output(Dut &d) {
    return sim::axis_ports(d.m_axis_tdata, d.m_axis_tvalid, d.m_axis_tready,
                           d.m_axis_tuser, d.m_axis_tlast);
  }
  static void reset(sim::Sim<Dut> &s) {
    s.reset(s.dut().aresetn, /*active_low=*/true);
  }

  // GUI controls, applied to the DUT at each input frame boundary.
  static std::vector<viewer::Knob> knobs() { return {{"invert_en", 1, 0, 1}}; }
  static void apply(Dut &d, std::span<const int> k) { d.invert_en = k[0] != 0; }

  // Golden model: what the RTL should output for `in` with knob values `k`.
  static void reference(const Frame &in, std::span<const int> k, Frame &out) {
    out = in;
    if (!k[0]) {
      return;
    }
    const FrameFormat &f = in.format();
    const uint32_t mask = (1u << pixel_bits(f.format)) - 1;
    std::vector<uint32_t> px(f.width);
    for (uint32_t y = 0; y < f.height; ++y) {
      in.read_row(y, px.data());
      for (auto &v : px) {
        v = ~v & mask;
      }
      out.write_row(y, px.data());
    }
  }
};

} // namespace

int main(int argc, char **argv) {
  try {
    return viewer::run_cli(
        argc, argv,
        [](const viewer::PipelineConfig &cfg) {
          return std::make_unique<viewer::VideoPipeline<InvertTraits>>(cfg);
        },
        "csi2sim viewer: axis_video_invert");
  } catch (const std::exception &e) {
    std::fprintf(stderr, "view_axis_invert: %s\n", e.what());
    return 1;
  }
}
