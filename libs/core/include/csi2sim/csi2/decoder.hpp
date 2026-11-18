#ifndef CSI2SIM_CSI2_DECODER_HPP
#define CSI2SIM_CSI2_DECODER_HPP

#include "csi2sim/csi2/packet.hpp"
#include "csi2sim/frame.hpp"

#include <cstdint>
#include <deque>
#include <span>

namespace csi2sim::csi2 {

struct DecoderStats {
  uint64_t packets = 0, frames = 0, lines = 0;
  uint64_t ecc_corrected = 0;     ///< informational, not an error
  uint64_t ecc_uncorrectable = 0; ///< rest of burst dropped
  uint64_t crc_errors = 0;        ///< line still delivered
  uint64_t truncated_packets = 0; ///< burst ended before WC + CRC bytes
  /// long packet WC != expected line payload size
  uint64_t word_count_errors = 0;
  uint64_t unexpected_data_type = 0; ///< long packet DT != expected format
  /// frame line count != height, or line outside frame
  uint64_t line_count_errors = 0;
  uint64_t fs_without_fe = 0;
  uint64_t fe_without_fs = 0;
  uint64_t frame_number_errors = 0; ///< FE frame number != FS frame number

  uint64_t errors() const {
    return ecc_uncorrectable + crc_errors + truncated_packets +
           word_count_errors + unexpected_data_type + line_count_errors +
           fs_without_fe + fe_without_fs + frame_number_errors;
  }
};

/// Reference CSI-2 receiver: bursts of packet bytes -> frames + error
/// statistics.
class Decoder {
public:
  explicit Decoder(FrameFormat expected, uint8_t vc = 0);

  /// One HS burst (one or more packets back to back, sync byte already
  /// stripped).
  void push_burst(std::span<const uint8_t> bytes);

  /// Pop the oldest completed frame. Returns false if none.
  bool pop_frame(Frame &out);
  size_t frames_ready() const { return m_done.size(); }

  const DecoderStats &stats() const { return m_stats; }
  const FrameFormat &format() const { return m_fmt; }

private:
  FrameFormat m_fmt;
  uint8_t m_vc;
  DataType m_dt;
  size_t m_wc;
  DecoderStats m_stats;

  bool m_in_frame = false;
  uint16_t m_frame_number = 0;
  uint32_t m_line = 0;
  Frame m_cur;
  std::deque<Frame> m_done;
};

} // namespace csi2sim::csi2

#endif // CSI2SIM_CSI2_DECODER_HPP
