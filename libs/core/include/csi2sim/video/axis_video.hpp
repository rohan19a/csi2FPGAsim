#ifndef CSI2SIM_VIDEO_AXIS_VIDEO_HPP
#define CSI2SIM_VIDEO_AXIS_VIDEO_HPP

#include "csi2sim/frame.hpp"
#include "csi2sim/io/frame_io.hpp"
#include "csi2sim/rng.hpp"

#include <cstdint>
#include <deque>
#include <vector>

namespace csi2sim::video {

struct AxisVideoConfig {
  uint8_t ppc = 1; ///< pixels per beat: 1, 2, 4, 8
  /// tdata bits per pixel; 0 = significant bits rounded up to 8
  uint8_t pixel_bits = 0;
  uint32_t h_blank = 0; ///< idle cycles after each line (source)
  uint32_t v_blank = 0; ///< idle cycles after each frame (source)
  /// source: P(tvalid) per idle-free cycle; sink: P(tready)
  double valid_probability = 1.0;
  uint64_t seed = 1;

  /// Effective pixel stride for `fmt`. Throws Error if ppc*stride > 64 or width
  /// % ppc != 0.
  uint32_t stride_bits(const FrameFormat &fmt) const;
};

struct AxisBeat {
  uint64_t data = 0;
  bool user = false; ///< start of frame
  bool last = false; ///< end of line
  bool operator==(const AxisBeat &) const = default;
};

/// Source-side state machine: frames -> beats with blanking and random gaps.
/// Call next() exactly once per cycle; call accept() in the cycle the beat is
/// taken.
class BeatGenerator {
public:
  BeatGenerator(io::FrameSource &src, AxisVideoConfig cfg);

  /// Beat to present this cycle, or false for an idle cycle (tvalid low). A
  /// beat, once offered, is offered again unchanged until accept().
  bool next(AxisBeat &out);
  void accept();
  bool done() const { return m_done && !m_held; }
  uint64_t frames_sent() const { return m_frames_sent; }
  /// True when the next next() would ask the source for a new frame (amendment
  /// 14).
  bool wants_frame() const {
    return !m_held && m_idle == 0 && !m_have_frame && !m_done;
  }

private:
  void fill_line();
  bool fetch_frame();
  void end_of_line();

  io::FrameSource &m_src;
  AxisVideoConfig m_cfg;
  uint32_t m_stride;
  uint64_t m_pixel_mask;
  Bernoulli m_gate;
  Rng m_rng;
  uint32_t m_beats_per_line;
  std::vector<uint64_t> m_line; ///< current line, pre-packed into beats
  std::vector<uint32_t> m_px;   ///< scratch: one row of pixel values

  Frame m_frame;
  bool m_have_frame = false, m_held = false, m_done = false,
       m_line_ready = false;
  uint32_t m_bx = 0, m_y = 0, m_idle = 0; ///< m_bx = beat index within the line
  uint64_t m_frames_sent = 0;
  AxisBeat m_beat;
};

struct AssemblerStats {
  uint64_t beats = 0, frames = 0;
  uint64_t missing_sof = 0; ///< beats dropped while waiting for tuser
  /// tuser arrived before the previous frame finished
  uint64_t truncated_frames = 0;
  uint64_t early_eol = 0; ///< tlast before the line was full
  uint64_t late_eol = 0;  ///< line full without tlast (extra beats ignored)
  uint64_t protocol_violations = 0; ///< reported by the sink component
  uint64_t errors() const {
    return missing_sof + truncated_frames + early_eol + late_eol +
           protocol_violations;
  }
};

/// Sink-side: accepted beats -> frames, with AMD-video-IP-like
/// resynchronisation.
class FrameAssembler {
public:
  FrameAssembler(FrameFormat fmt, AxisVideoConfig cfg);

  void push(const AxisBeat &beat);
  bool pop_frame(Frame &out);
  size_t frames_ready() const { return m_done.size(); }
  const AssemblerStats &stats() const { return m_stats; }
  void note_protocol_violation() { ++m_stats.protocol_violations; }
  const FrameFormat &format() const { return m_fmt; }

private:
  void flush_line();
  void start_frame();
  void end_of_line();

  FrameFormat m_fmt;
  AxisVideoConfig m_cfg;
  uint32_t m_stride;
  uint64_t m_pixel_mask;
  uint32_t m_beats_per_line;
  /// beats of the current line, unpacked at tlast
  std::vector<uint64_t> m_line;
  std::vector<uint32_t> m_px; ///< scratch: one row of pixel values
  AssemblerStats m_stats;

  Frame m_cur;
  bool m_in_frame = false, m_line_overflow = false;
  uint32_t m_bx = 0, m_y = 0;
  std::deque<Frame> m_done;
};

// ---- per-cycle hot paths, inline (DESIGN §9.1 cost budget) ------------------

inline bool BeatGenerator::next(AxisBeat &out) {
  if (m_held) {
    out = m_beat;
    return true;
  }
  if (m_idle > 0) {
    --m_idle;
    return false;
  }
  if (!m_have_frame && !fetch_frame()) {
    return false;
  }
  if (!m_gate(m_rng)) {
    return false;
  }
  if (!m_line_ready) {
    fill_line();
  }

  m_beat = {m_line[m_bx], m_bx == 0 && m_y == 0, m_bx + 1 == m_beats_per_line};
  m_held = true;
  out = m_beat;
  return true;
}

inline void BeatGenerator::accept() {
  if (!m_held) {
    return;
  }
  m_held = false;
  if (++m_bx == m_beats_per_line) {
    end_of_line();
  }
}

inline void FrameAssembler::push(const AxisBeat &b) {
  ++m_stats.beats;
  if (b.user) {
    start_frame();
  }
  if (!m_in_frame) {
    ++m_stats.missing_sof;
    return;
  }
  if (m_bx < m_beats_per_line) {
    m_line[m_bx++] = b.data;
    if (m_bx == m_beats_per_line && !b.last) {
      ++m_stats.late_eol;
      m_line_overflow = true;
    }
  }
  if (b.last) {
    end_of_line();
  }
}

} // namespace csi2sim::video

#endif // CSI2SIM_VIDEO_AXIS_VIDEO_HPP
