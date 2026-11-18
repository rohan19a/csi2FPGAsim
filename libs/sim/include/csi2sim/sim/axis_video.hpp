#ifndef CSI2SIM_SIM_AXIS_VIDEO_HPP
#define CSI2SIM_SIM_AXIS_VIDEO_HPP

// AXI4-Stream video source/sink components (DESIGN §9.3).

#include <cstddef>

#include "csi2sim/sim/ports.hpp"
#include "csi2sim/sim/sim.hpp"
#include "csi2sim/video/axis_video.hpp"

namespace csi2sim::sim {

/// Drives frames from a FrameSource into a DUT's AXI4-Stream video slave port.
template <class TData> class AxisVideoSource : public Component {
public:
  AxisVideoSource(io::FrameSource &src, AxisPorts<TData> ports,
                  video::AxisVideoConfig cfg = {})
      : m_gen(src, cfg), m_ports(ports) {
    if (std::size_t{cfg.ppc} * cfg.stride_bits(src.format()) >
        8 * sizeof(TData)) {
      throw Error(
          "AxisVideoSource: ppc * pixel_bits wider than the tdata port");
    }
  }

  void on_reset() override {
    m_ports.tvalid = 0;
    m_valid = false;
  }
  void drive() override {
    // frame boundary, next frame not available yet
    if (m_hold && m_gen.wants_frame()) {
      m_ports.tvalid = 0;
      m_valid = false;
      return;
    }
    video::AxisBeat b;
    m_valid = m_gen.next(b);
    m_ports.tvalid = m_valid;
    if (m_valid) {
      m_ports.tdata = static_cast<TData>(b.data);
      m_ports.tuser = b.user;
      m_ports.tlast = b.last;
    }
  }
  void sample() override {
    if (m_valid && m_ports.tready) {
      m_gen.accept();
    }
  }

  bool done() const { return m_gen.done(); }
  uint64_t frames_sent() const { return m_gen.frames_sent(); }

  /// While true, the source stays idle at a frame boundary instead of fetching
  /// the next frame; mid-frame it has no effect (amendment 14). For sources fed
  /// by another model.
  void hold_frames(bool hold) { m_hold = hold; }

private:
  video::BeatGenerator m_gen;
  AxisPorts<TData> m_ports;
  bool m_valid = false, m_hold = false;
};

/// Receives a DUT's AXI4-Stream video master port into frames; randomises
/// tready with cfg.valid_probability and checks the AXI hold rules on the DUT's
/// output.
template <class TData> class AxisVideoSink : public Component {
public:
  AxisVideoSink(AxisPorts<TData> ports, FrameFormat fmt,
                video::AxisVideoConfig cfg = {})
      : m_asm(fmt, cfg), m_ports(ports), m_ready_gate(cfg.valid_probability),
        m_rng(cfg.seed ^ 0x9E3779B97F4A7C15ull) {
    if (std::size_t{cfg.ppc} * cfg.stride_bits(fmt) > 8 * sizeof(TData)) {
      throw Error("AxisVideoSink: ppc * pixel_bits wider than the tdata port");
    }
  }

  void on_reset() override {
    m_ports.tready = 0;
    m_ready = m_stalled = false;
  }
  void drive() override {
    m_ready = m_ready_gate(m_rng);
    m_ports.tready = m_ready;
  }
  void sample() override {
    const bool valid = m_ports.tvalid;
    const video::AxisBeat beat{static_cast<uint64_t>(m_ports.tdata),
                               m_ports.tuser != 0, m_ports.tlast != 0};
    if (m_stalled && (!valid || !(beat == m_held))) {
      m_asm.note_protocol_violation();
    }
    if (valid && m_ready) {
      m_asm.push(beat);
    }
    m_stalled = valid && !m_ready;
    m_held = beat;
  }

  size_t frames_ready() const { return m_asm.frames_ready(); }
  bool pop_frame(Frame &out) { return m_asm.pop_frame(out); }
  const video::AssemblerStats &stats() const { return m_asm.stats(); }

private:
  video::FrameAssembler m_asm;
  AxisPorts<TData> m_ports;
  Bernoulli m_ready_gate;
  Rng m_rng;
  bool m_ready = false, m_stalled = false;
  video::AxisBeat m_held;
};

} // namespace csi2sim::sim

#endif // CSI2SIM_SIM_AXIS_VIDEO_HPP
