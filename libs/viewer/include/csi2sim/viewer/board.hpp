#ifndef CSI2SIM_VIEWER_BOARD_HPP
#define CSI2SIM_VIEWER_BOARD_HPP

// Viewer model shared between the simulation thread and the GUI thread (DESIGN
// §15.3). Pure C++: no SDL, no Verilator.

#include "csi2sim/csi2/decoder.hpp"
#include "csi2sim/csi2/packet.hpp"
#include "csi2sim/frame.hpp"
#include "csi2sim/phy/ppi.hpp"
#include "csi2sim/video/axis_video.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace csi2sim::viewer {

/// AXI4-Stream signals of one port in one cycle, as seen at the rising edge.
struct AxisSample {
  uint64_t data = 0;
  uint8_t valid = 0, ready = 0, user = 0, last = 0;
};

/// Everything the waveform panels show for one cycle.
struct CycleSample {
  uint64_t cycle = 0;
  phy::PpiCycle lanes;
  AxisSample in, out;
};

/// One burst (= one packet) as seen by the CSI-2 RX model.
struct PacketInfo {
  uint64_t cycle = 0; ///< cycle at which the burst ended
  csi2::PacketHeader header;
  csi2::EccResult ecc = csi2::EccResult::Ok;
  bool long_packet = false;
  bool crc_ok = true;     ///< long packets only
  bool truncated = false; ///< burst shorter than header (+ WC + CRC)
  uint32_t bytes = 0;     ///< burst length
};

/// A DUT control exposed in the GUI. max == 1 renders as a checkbox.
struct Knob {
  std::string name;
  int value = 0, min = 0, max = 1;
};

/// One picture panel.
struct Image {
  Frame frame;
  uint64_t index = 0;   ///< frame number shown (1-based; 0 = nothing yet)
  uint32_t line = 0;    ///< next line being painted (live panels)
  uint64_t version = 0; ///< bumps whenever pixels change
};

struct LinkStats {
  uint64_t frames_sent = 0, bursts_sent = 0;
  uint64_t frames_decoded = 0;
  uint64_t dropped_frames = 0; ///< RX queue overflow
  uint32_t queue_depth = 0;    ///< decoded frames waiting for the DUT
  uint32_t queue_capacity = 0;
};

struct AxisStats {
  uint64_t beats_in = 0, beats_out = 0;
  uint64_t stall_in = 0;  ///< cycles with s_axis tvalid && !tready
  uint64_t stall_out = 0; ///< cycles with m_axis tvalid && !tready
  uint64_t frames_in = 0, frames_out = 0;
};

struct GoldenStats {
  bool enabled = false;
  uint64_t checked = 0, mismatched = 0;
  FrameDiff last;              ///< most recent compare
  uint64_t last_bad_frame = 0; ///< 1-based output frame of the last mismatch
};

/// Everything the GUI draws. The simulation fills one under the Board lock.
struct Snapshot {
  uint64_t version = 0;
  uint64_t cycle = 0;
  double cycles_per_second = 0; ///< measured by the worker
  bool done = false, running = false;
  std::string title;
  std::string error; ///< simulation exception text, if any

  Image source, dut_in, dut_out;
  std::vector<CycleSample> wave;   ///< oldest .. newest
  std::vector<PacketInfo> packets; ///< oldest .. newest
  uint8_t lanes = 0;
  uint32_t pixel_bits = 0; ///< significant bits of tdata per pixel
  uint32_t tdata_bits = 0;

  LinkStats link;
  phy::PpiReceiverStats rx;
  csi2::DecoderStats decoder;
  AxisStats axis;
  video::AssemblerStats assembler;
  GoldenStats golden;
  std::vector<Knob> knobs;

  /// Errors anywhere in the chain (link, decoder, AXIS assembler, golden).
  /// Drops are not errors: they are what a real receiver does when the consumer
  /// is too slow.
  uint64_t errors() const {
    return rx.lane_errors + decoder.errors() + assembler.errors() +
           golden.mismatched;
  }
};

/// GUI → simulation requests.
struct Controls {
  bool running = true;
  uint32_t step_frames = 0; ///< pending "run to the next output frame" requests
  uint64_t step_cycles = 0; ///< pending single cycles
  double cycles_per_second = 0; ///< speed limit; 0 = as fast as possible
  bool restart = false, quit = false;
  std::vector<int> knobs;  ///< requested knob values (empty = defaults)
  uint64_t generation = 0; ///< bumped on every change
};

/// The only object shared by the two threads. Locks are taken per publish/read,
/// never per cycle.
class Board {
public:
  /// Simulation thread: fill the snapshot in place, then bump its version.
  void publish(const std::function<void(Snapshot &)> &fill);
  /// GUI thread: copy the snapshot if it changed since `out.version`. Returns
  /// false if nothing changed. (A full copy: a few MB at most, well below
  /// memcpy speed.)
  bool read_if_newer(Snapshot &out) const;

  Controls controls() const;
  void update_controls(const std::function<void(Controls &)> &f);

private:
  mutable std::mutex m_mu;
  Snapshot m_snap;
  Controls m_ctl;
};

} // namespace csi2sim::viewer

#endif // CSI2SIM_VIEWER_BOARD_HPP
