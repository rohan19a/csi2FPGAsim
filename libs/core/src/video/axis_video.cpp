#include "csi2sim/video/axis_video.hpp"

#include "csi2sim/error.hpp"

#include <string>
#include <utility>

namespace csi2sim::video {

uint32_t AxisVideoConfig::stride_bits(const FrameFormat &fmt) const {
  const uint32_t stride =
      pixel_bits ? pixel_bits : (csi2sim::pixel_bits(fmt.format) + 7) / 8 * 8;
  if (ppc == 0 || (ppc & (ppc - 1)) != 0 || ppc > 8) {
    throw Error("AxisVideoConfig: ppc must be 1, 2, 4 or 8");
  }
  if (stride < csi2sim::pixel_bits(fmt.format)) {
    throw Error(
        "AxisVideoConfig: pixel_bits smaller than the format's pixel size");
  }
  if (uint32_t{ppc} * stride > 64) {
    throw Error(
        "AxisVideoConfig: ppc * pixel_bits = " + std::to_string(ppc * stride) +
        " exceeds 64 (VlWide ports not supported in v1)");
  }
  if (fmt.width % ppc != 0) {
    throw Error("AxisVideoConfig: frame width must be a multiple of ppc");
  }
  return stride;
}

namespace {
uint64_t mask_bits(uint32_t n) {
  return n >= 64 ? ~uint64_t{0} : (uint64_t{1} << n) - 1;
}
} // namespace

// ---- BeatGenerator ----------------------------------------------------------

BeatGenerator::BeatGenerator(io::FrameSource &src, AxisVideoConfig cfg)
    : m_src(src), m_cfg(cfg), m_stride(cfg.stride_bits(src.format())),
      m_pixel_mask(mask_bits(pixel_bits(src.format().format))),
      m_gate(cfg.valid_probability), m_rng(cfg.seed),
      m_beats_per_line(src.format().width / cfg.ppc), m_line(m_beats_per_line),
      m_px(src.format().width) {}

// Hot path is per *line*, not per beat: pack the whole line once, then next()
// only indexes.
void BeatGenerator::fill_line() {
  m_frame.read_row(m_y, m_px.data());
  const uint32_t ppc = m_cfg.ppc;
  if (ppc == 1) {
    for (uint32_t b = 0; b < m_beats_per_line; ++b) {
      m_line[b] = m_px[b] & m_pixel_mask;
    }
  } else {
    for (uint32_t b = 0, x = 0; b < m_beats_per_line; ++b) {
      uint64_t data = 0;
      for (uint32_t k = 0; k < ppc; ++k, ++x) {
        data |= (m_px[x] & m_pixel_mask) << (k * m_stride);
      }
      m_line[b] = data;
    }
  }
  m_line_ready = true;
}

bool BeatGenerator::fetch_frame() {
  if (m_done || !m_src.next(m_frame)) {
    m_done = true;
    return false;
  }
  if (m_frame.format().width / m_cfg.ppc != m_beats_per_line) {
    throw Error("BeatGenerator: source changed frame width mid-stream");
  }
  m_have_frame = true;
  m_bx = m_y = 0;
  return true;
}

void BeatGenerator::end_of_line() {
  m_bx = 0;
  m_line_ready = false;
  m_idle = m_cfg.h_blank;
  if (++m_y < m_frame.format().height) {
    return;
  }
  m_have_frame = false;
  m_idle += m_cfg.v_blank;
  ++m_frames_sent;
}

// ---- FrameAssembler ---------------------------------------------------------

FrameAssembler::FrameAssembler(FrameFormat fmt, AxisVideoConfig cfg)
    : m_fmt(fmt), m_cfg(cfg), m_stride(cfg.stride_bits(fmt)),
      m_pixel_mask(mask_bits(pixel_bits(fmt.format))),
      m_beats_per_line(fmt.width / cfg.ppc), m_line(m_beats_per_line),
      m_px(fmt.width), m_cur(fmt) {}

// Beats are buffered per line and unpacked in one tight loop at tlast.
void FrameAssembler::flush_line() {
  // Beats not received (early tlast) keep their previous contents.
  const uint32_t ppc = m_cfg.ppc;
  if (m_bx < m_beats_per_line) {
    m_cur.read_row(m_y, m_px.data());
  }
  for (uint32_t b = 0, x = 0; b < m_bx; ++b) {
    for (uint32_t k = 0; k < ppc; ++k, ++x) {
      m_px[x] =
          static_cast<uint32_t>((m_line[b] >> (k * m_stride)) & m_pixel_mask);
    }
  }
  m_cur.write_row(m_y, m_px.data());
}

void FrameAssembler::start_frame() {
  if (m_in_frame && (m_bx != 0 || m_y != 0)) {
    ++m_stats.truncated_frames;
  }
  m_in_frame = true;
  m_bx = m_y = 0;
  m_line_overflow = false;
}

void FrameAssembler::end_of_line() {
  if (m_bx < m_beats_per_line && !m_line_overflow) {
    ++m_stats.early_eol;
  }
  flush_line();
  m_bx = 0;
  m_line_overflow = false;
  if (++m_y < m_fmt.height) {
    return;
  }
  m_done.push_back(m_cur);
  ++m_stats.frames;
  m_in_frame = false;
  m_y = 0;
}

bool FrameAssembler::pop_frame(Frame &out) {
  if (m_done.empty()) {
    return false;
  }
  out = std::move(m_done.front());
  m_done.pop_front();
  return true;
}

} // namespace csi2sim::video
