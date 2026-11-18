#ifndef CSI2SIM_VIEWER_PIPELINE_HPP
#define CSI2SIM_VIEWER_PIPELINE_HPP

// Simulation side of the viewer (DESIGN §15.3): the abstract pipeline the GUI
// drives, and small helpers used by pipelines.

#include "csi2sim/io/frame_io.hpp"
#include "csi2sim/viewer/board.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>

namespace csi2sim::viewer {

/// One running simulation. Created, run and destroyed on the worker thread
/// only.
class Pipeline {
public:
  virtual ~Pipeline() = default;
  /// Run up to `max_cycles`. If `stop_on_frame`, return right after an output
  /// frame completes. Returns the cycles actually run (0 once done()).
  virtual uint64_t run(uint64_t max_cycles, bool stop_on_frame) = 0;
  virtual bool done() const = 0;
  virtual uint64_t
  output_frames() const = 0; ///< frames completed at the DUT output
  /// Requested knob values, applied at the next input frame start.
  virtual void set_knobs(std::span<const int> values) = 0;
  /// Copy current state into `s` (called with the Board lock held). Images
  /// whose version equals the one already in `s` must not be copied.
  virtual void publish(Snapshot &s) = 0;
};

using PipelineFactory = std::function<std::unique_ptr<Pipeline>()>;
using SourceFactory = std::function<std::unique_ptr<io::FrameSource>()>;

/// Settings of the camera → CSI-2 → RX → DUT chain (DESIGN §15.1).
struct PipelineConfig {
  SourceFactory open_source; ///< re-called to loop
  bool loop = true;
  phy::PpiConfig link{
      .lanes = 2, .lp_gap_cycles = 16, .frame_gap_cycles = 1000};
  csi2::EncoderConfig encoder{.line_sync_packets = true};
  video::AxisVideoConfig axis_in{}, axis_out{.seed = 2};
  /// decoded frames buffered before the DUT; overflow drops
  uint32_t rx_queue_frames = 2;
  uint32_t wave_cycles = 2048; ///< waveform history
  uint32_t packet_history = 64;
  /// optional: DUT output frames written with io::FfmpegSink
  std::string output_path;
  double output_fps = 30;
};

struct HeadlessResult {
  Snapshot snapshot;
  double seconds = 0;
  bool timed_out = false;
};

/// Run without a window until `frames` output frames (or done, or
/// `max_cycles`).
HeadlessResult run_headless(Pipeline &p, uint64_t frames, uint64_t max_cycles);

/// Plays a source, optionally forever by re-opening it when it runs out (ffmpeg
/// sources cannot rewind). A pass that yields no frames ends the stream. Every
/// re-opened source must have the same format (Error otherwise).
class RepeatSource : public io::FrameSource {
public:
  RepeatSource(SourceFactory open, bool loop);
  const FrameFormat &format() const override { return m_src->format(); }
  bool next(Frame &out) override;
  uint64_t frames() const { return m_frames; } ///< frames delivered so far
  uint64_t loops() const { return m_loops; } ///< times the source was re-opened

private:
  SourceFactory m_open;
  std::unique_ptr<io::FrameSource> m_src;
  bool m_loop;
  uint64_t m_frames = 0, m_loops = 0, m_frames_this_pass = 0;
};

/// Parse one burst (one packet): header with ECC, and for long packets length
/// and CRC.
PacketInfo inspect_packet(std::span<const uint8_t> burst, uint64_t cycle);

/// Short name of a data type for display: "FS", "LS", "YUV422_8", "0x31", ...
std::string data_type_name(csi2::DataType dt);

} // namespace csi2sim::viewer

#endif // CSI2SIM_VIEWER_PIPELINE_HPP
