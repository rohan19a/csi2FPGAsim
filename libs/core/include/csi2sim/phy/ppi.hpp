#ifndef CSI2SIM_PHY_PPI_HPP
#define CSI2SIM_PHY_PPI_HPP

#include "csi2sim/csi2/decoder.hpp"
#include "csi2sim/csi2/encoder.hpp"
#include "csi2sim/io/frame_io.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <utility>
#include <vector>

namespace csi2sim::phy {

struct PpiConfig {
  uint8_t lanes = 2;                  ///< 1..4
  uint32_t lp_gap_cycles = 16;        ///< idle cycles between bursts (>= 1)
  uint32_t frame_gap_cycles = 1000;   ///< extra idle cycles after FE
  std::array<uint8_t, 4> lane_skew{}; ///< per-lane delay in cycles

  void validate() const; ///< throws Error
};

/// One byte-clock cycle of the D-PHY RX PPI. Lane i: data bits [8i+7:8i], flag
/// bit i.
struct PpiCycle {
  uint32_t data = 0;
  uint8_t valid = 0;  ///< RxValidHS
  uint8_t active = 0; ///< RxActiveHS
  uint8_t sync = 0;   ///< RxSyncHS: with the first byte of each lane's burst
  bool operator==(const PpiCycle &) const = default;
};

/// Frames -> CSI-2 packets -> per-lane PPI cycles (DESIGN §7). One packet per
/// burst.
class PpiTransmitter {
public:
  PpiTransmitter(io::FrameSource &src, csi2::Encoder &enc, PpiConfig cfg);

  PpiCycle next(); ///< advance one byte-clock cycle
  bool done() const { return m_done; }
  uint64_t bursts_sent() const { return m_bursts; }
  uint64_t frames_sent() const { return m_frames; }

private:
  bool start_burst();

  io::FrameSource &m_src;
  csi2::Encoder &m_enc;
  PpiConfig m_cfg;

  Frame m_frame;
  csi2::EncodedFrame m_ef;
  size_t m_pkt = 0;
  bool m_have_frame = false, m_in_burst = false, m_done = false;
  const uint8_t *m_burst = nullptr;
  uint32_t m_burst_pos = 0, m_burst_cycles = 0, m_gap = 0;
  std::array<uint32_t, 4> m_lane_len{};
  uint64_t m_bursts = 0, m_frames = 0;
};

struct PpiReceiverStats {
  uint64_t bursts = 0;
  /// lanes with inconsistent byte counts or missing sync
  uint64_t lane_errors = 0;
};

/// PPI cycles -> bursts (lane merge, undoes skew) -> Decoder::push_burst.
class PpiReceiver {
public:
  PpiReceiver(csi2::Decoder &dec, uint8_t lanes);
  void push(const PpiCycle &c);
  const PpiReceiverStats &stats() const { return m_stats; }
  /// Called with each merged burst just before it is decoded (amendment 15).
  void set_burst_observer(std::function<void(std::span<const uint8_t>)> f) {
    m_observer = std::move(f);
  }

private:
  void end_burst();

  csi2::Decoder &m_dec;
  uint8_t m_lanes;
  bool m_in_burst = false;
  std::array<std::vector<uint8_t>, 4> m_lane_bytes;
  std::array<bool, 4> m_lane_synced{};
  std::vector<uint8_t> m_merged;
  PpiReceiverStats m_stats;
  std::function<void(std::span<const uint8_t>)> m_observer;
};

} // namespace csi2sim::phy

#endif // CSI2SIM_PHY_PPI_HPP
