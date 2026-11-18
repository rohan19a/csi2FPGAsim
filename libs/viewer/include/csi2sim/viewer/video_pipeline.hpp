#ifndef CSI2SIM_VIEWER_VIDEO_PIPELINE_HPP
#define CSI2SIM_VIEWER_VIDEO_PIPELINE_HPP

// The viewer's simulation (DESIGN §15.1): camera model → CSI-2 link (PPI) →
// CSI-2 RX model → AXI4-Stream → DUT (Verilator) → AXI4-Stream sink → golden
// check. Header-only; needs verilated.h. The GUI drives it through
// viewer::Pipeline.

#include "csi2sim/csi2sim.hpp"
#include "csi2sim/sim/axis_video.hpp"
#include "csi2sim/sim/sim.hpp"
#include "csi2sim/viewer/image.hpp"
#include "csi2sim/viewer/pipeline.hpp"

#include <algorithm>
#include <concepts>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace csi2sim::viewer {

namespace detail {
template <class P> struct AxisPortsData;
template <class T> struct AxisPortsData<sim::AxisPorts<T>> {
  using type = T;
};

template <class T>
concept TraitsHaveKnobs = requires {
  { T::knobs() } -> std::convertible_to<std::vector<Knob>>;
};
template <class T>
concept TraitsHaveApply =
    requires(typename T::Dut &d, std::span<const int> k) { T::apply(d, k); };
template <class T>
concept TraitsHaveReference =
    requires(const Frame &in, std::span<const int> k, Frame &out) {
      T::reference(in, k, out);
    };
} // namespace detail

/// See DESIGN §15.3 for the Traits concept:
///   using Dut; static constexpr const char* kName;
///   static sim::AxisPorts<T> input(Dut&), output(Dut&);  static void
///   reset(sim::Sim<Dut>&); optional: knobs(), apply(Dut&, span<const int>),
///   reference(const Frame&, span<const int>, Frame&)
template <class Traits> class VideoPipeline : public Pipeline {
  using Dut = typename Traits::Dut;
  using InPorts = decltype(Traits::input(std::declval<Dut &>()));
  using OutPorts = decltype(Traits::output(std::declval<Dut &>()));
  using TIn = typename detail::AxisPortsData<InPorts>::type;
  using TOut = typename detail::AxisPortsData<OutPorts>::type;
  static constexpr bool kHasReference = detail::TraitsHaveReference<Traits>;

public:
  explicit VideoPipeline(PipelineConfig cfg)
      : m_cfg(std::move(cfg)), m_camera(m_cfg.open_source, m_cfg.loop),
        m_tap(*this), m_fmt(m_camera.format()), m_encoder(m_cfg.encoder),
        m_decoder(m_fmt, m_cfg.encoder.vc), m_tx(m_tap, m_encoder, m_cfg.link),
        m_rx(m_decoder, m_cfg.link.lanes), m_rx_source(*this),
        m_dut_in(m_rx_source, Traits::input(m_sim.dut()), m_cfg.axis_in),
        m_dut_out(Traits::output(m_sim.dut()), m_fmt, m_cfg.axis_out),
        m_in_ports(Traits::input(m_sim.dut())),
        m_out_ports(Traits::output(m_sim.dut())),
        m_paint_in(m_fmt, m_cfg.axis_in), m_paint_out(m_fmt, m_cfg.axis_out),
        m_link(*this), m_probe(*this),
        m_ring(std::max<uint32_t>(m_cfg.wave_cycles, 1)) {
    if constexpr (detail::TraitsHaveKnobs<Traits>) {
      m_knobs = Traits::knobs();
    }
    for (const auto &k : m_knobs) {
      m_requested.push_back(k.value);
    }

    m_rx.set_burst_observer([this](std::span<const uint8_t> b) {
      m_packets.push_back(inspect_packet(b, m_sim.cycle()));
      if (m_packets.size() > m_cfg.packet_history) {
        m_packets.pop_front();
      }
    });
    if (!m_cfg.output_path.empty()) {
      m_out_file = std::make_unique<io::FfmpegSink>(m_cfg.output_path, m_fmt,
                                                    m_cfg.output_fps);
    }

    // Order matters: the link decides hold_frames() before the AXIS source
    // drives, and the probe samples after the sink has taken this cycle's beat.
    m_sim.add(m_link);
    m_sim.add(m_dut_in);
    m_sim.add(m_dut_out);
    m_sim.add(m_probe);
    Traits::reset(m_sim);
    apply_knobs();
  }

  ~VideoPipeline() override {
    if (m_out_file) {
      m_out_file->close();
    }
  }

  VideoPipeline(const VideoPipeline &) = delete;
  VideoPipeline &operator=(const VideoPipeline &) = delete;

  uint64_t run(uint64_t max_cycles, bool stop_on_frame) override {
    const uint64_t frames0 = m_out_frames;
    uint64_t n = 0;
    while (n < max_cycles && !done()) {
      m_sim.step();
      ++n;
      if (stop_on_frame && m_out_frames != frames0) {
        break;
      }
    }
    return n;
  }

  bool done() const override {
    return m_dut_in.done() && m_out_frames >= m_dut_in.frames_sent();
  }
  uint64_t output_frames() const override { return m_out_frames; }

  void set_knobs(std::span<const int> v) override {
    for (size_t i = 0; i < m_requested.size() && i < v.size(); ++i) {
      m_requested[i] = std::clamp(v[i], m_knobs[i].min, m_knobs[i].max);
    }
  }

  void publish(Snapshot &s) override {
    s.cycle = m_sim.cycle();
    s.done = done();
    s.title = Traits::kName;
    s.lanes = m_cfg.link.lanes;
    s.pixel_bits = pixel_bits(m_fmt.format);
    s.tdata_bits = 8 * sizeof(TIn);

    if (s.source.version != m_source.version) {
      s.source = m_source;
    }
    copy_live(m_paint_in, m_in_id, s.dut_in);
    copy_live(m_paint_out, m_out_id, s.dut_out);

    const uint64_t have = std::min<uint64_t>(m_recorded, m_ring.size());
    s.wave.resize(have);
    for (uint64_t i = 0; i < have; ++i) {
      s.wave[i] = m_ring[(m_recorded - have + i) % m_ring.size()];
    }
    s.packets.assign(m_packets.begin(), m_packets.end());

    s.link = {.frames_sent = m_tx.frames_sent(),
              .bursts_sent = m_tx.bursts_sent(),
              .frames_decoded = m_decoder.stats().frames,
              .dropped_frames = m_dropped,
              .queue_depth = static_cast<uint32_t>(m_decoder.frames_ready()),
              .queue_capacity = m_cfg.rx_queue_frames};
    s.rx = m_rx.stats();
    s.decoder = m_decoder.stats();
    m_stream_stats.frames_in = m_dut_in.frames_sent();
    m_stream_stats.frames_out = m_out_frames;
    s.axis = m_stream_stats;
    s.assembler = m_dut_out.stats();
    s.golden = m_golden;
    s.knobs = m_knobs;
  }

  /// Direct access for tests and headless use.
  sim::Sim<Dut> &sim() { return m_sim; }
  const FrameFormat &format() const { return m_fmt; }

private:
  // Camera output tap: frames handed to the CSI-2 encoder.
  class TapSource : public io::FrameSource {
  public:
    explicit TapSource(VideoPipeline &p) : m_pipe(p) {}
    const FrameFormat &format() const override { return m_pipe.m_fmt; }
    bool next(Frame &out) override {
      if (!m_pipe.m_camera.next(out)) {
        return false;
      }
      m_pipe.m_source.frame = out;
      m_pipe.m_source.index = m_pipe.m_camera.frames();
      ++m_pipe.m_source.version;
      return true;
    }

  private:
    VideoPipeline &m_pipe;
  };

  // CSI-2 RX output: decoded frames, taken by the AXIS source. Only asked for a
  // frame when one is ready or the link has finished (hold_frames, amendment
  // 14).
  class RxSource : public io::FrameSource {
  public:
    explicit RxSource(VideoPipeline &p) : m_pipe(p) {}
    const FrameFormat &format() const override { return m_pipe.m_fmt; }
    bool next(Frame &out) override {
      if (!m_pipe.m_decoder.pop_frame(out)) {
        return false;
      }
      ++m_pipe.m_taken;
      m_pipe.apply_knobs(); // input frame boundary: new knob values take effect
      InFlight f{
          .id = m_pipe.m_taken, .input = {}, .knobs = m_pipe.m_requested};
      if constexpr (kHasReference) {
        f.input = out;
      }
      m_pipe.m_in_flight.push_back(std::move(f));
      m_pipe.m_in_id = m_pipe.m_taken;
      return true;
    }

  private:
    VideoPipeline &m_pipe;
  };

  // Per cycle: one PPI byte-clock cycle of the camera link into the RX model.
  class Link : public sim::Component {
  public:
    explicit Link(VideoPipeline &p) : m_pipe(p) {}
    void drive() override {
      VideoPipeline &p = m_pipe;
      p.m_cur.lanes = p.m_tx.next();
      p.m_rx.push(p.m_cur.lanes);
      // RX overflow
      while (p.m_decoder.frames_ready() > p.m_cfg.rx_queue_frames) {
        p.m_decoder.pop_frame(p.m_scratch);
        ++p.m_taken;
        ++p.m_dropped;
      }
      p.m_dut_in.hold_frames(p.m_decoder.frames_ready() == 0 && !p.m_tx.done());
    }

  private:
    VideoPipeline &m_pipe;
  };

  // Per cycle: record both AXIS ports, paint live panels, check finished
  // frames.
  class Probe : public sim::Component {
  public:
    explicit Probe(VideoPipeline &p) : m_pipe(p) {}
    void sample() override {
      VideoPipeline &p = m_pipe;
      p.m_cur.cycle = p.m_sim.cycle();
      p.m_cur.in = read(p.m_in_ports);
      p.m_cur.out = read(p.m_out_ports);
      const auto &in = p.m_cur.in;
      const auto &out = p.m_cur.out;
      if (in.valid && in.ready) {
        ++p.m_stream_stats.beats_in;
        p.m_paint_in.push({in.data, in.user != 0, in.last != 0});
      } else if (in.valid) {
        ++p.m_stream_stats.stall_in;
      }
      if (out.valid && out.ready) {
        ++p.m_stream_stats.beats_out;
        if (out.user) {
          p.m_out_id = p.m_in_flight.empty() ? 0 : p.m_in_flight.front().id;
        }
        p.m_paint_out.push({out.data, out.user != 0, out.last != 0});
      } else if (out.valid) {
        ++p.m_stream_stats.stall_out;
      }
      p.m_ring[p.m_recorded++ % p.m_ring.size()] = p.m_cur;
      while (p.m_dut_out.pop_frame(p.m_out_frame)) {
        p.finish_frame();
      }
    }

  private:
    template <class Ports> static AxisSample read(const Ports &q) {
      return {static_cast<uint64_t>(q.tdata), q.tvalid, q.tready, q.tuser,
              q.tlast};
    }
    VideoPipeline &m_pipe;
  };

  struct InFlight {
    uint64_t id = 0; ///< camera frame number
    Frame input;     ///< kept only when there is a reference model
    std::vector<int> knobs;
  };

  void apply_knobs() {
    for (size_t i = 0; i < m_knobs.size(); ++i) {
      m_knobs[i].value = m_requested[i];
    }
    if constexpr (detail::TraitsHaveApply<Traits>) {
      Traits::apply(m_sim.dut(), m_requested);
    }
  }

  void finish_frame() {
    ++m_out_frames;
    InFlight f;
    if (!m_in_flight.empty()) {
      f = std::move(m_in_flight.front());
      m_in_flight.pop_front();
    }
    if constexpr (kHasReference) {
      m_golden.enabled = true;
      if (f.input.format().width != 0) {
        Traits::reference(f.input, f.knobs, m_ref);
        m_golden.last = compare_frames(m_ref, m_out_frame);
        ++m_golden.checked;
        if (m_golden.last) {
          ++m_golden.mismatched;
          m_golden.last_bad_frame = f.id;
        }
      }
    }
    if (m_out_file) {
      m_out_file->write(m_out_frame);
    }
  }

  void copy_live(const LivePainter &paint, uint64_t id, Image &dst) const {
    if (dst.version != paint.version()) {
      dst.frame = paint.frame();
      dst.version = paint.version();
    }
    dst.line = paint.line();
    dst.index = id;
  }

  PipelineConfig m_cfg;
  RepeatSource m_camera;
  TapSource m_tap;
  FrameFormat m_fmt;
  csi2::Encoder m_encoder;
  csi2::Decoder m_decoder;
  phy::PpiTransmitter m_tx;
  phy::PpiReceiver m_rx;
  RxSource m_rx_source;
  sim::Sim<Dut> m_sim;
  sim::AxisVideoSource<TIn> m_dut_in;
  sim::AxisVideoSink<TOut> m_dut_out;
  InPorts m_in_ports;
  OutPorts m_out_ports;
  LivePainter m_paint_in, m_paint_out;
  Link m_link;
  Probe m_probe;

  std::vector<CycleSample> m_ring;
  uint64_t m_recorded = 0;
  CycleSample m_cur;
  std::deque<PacketInfo> m_packets;

  std::vector<Knob> m_knobs;
  std::vector<int> m_requested;
  std::deque<InFlight> m_in_flight;
  uint64_t m_taken = 0, m_dropped = 0, m_out_frames = 0, m_in_id = 0,
           m_out_id = 0;
  Image m_source;
  AxisStats m_stream_stats;
  GoldenStats m_golden;
  Frame m_scratch, m_out_frame, m_ref;
  std::unique_ptr<io::FfmpegSink> m_out_file;
};

} // namespace csi2sim::viewer

#endif // CSI2SIM_VIEWER_VIDEO_PIPELINE_HPP
