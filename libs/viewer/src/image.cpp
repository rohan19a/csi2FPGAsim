#include "csi2sim/viewer/image.hpp"

#include <algorithm>
#include <cstddef>

namespace csi2sim::viewer {

namespace {

uint64_t mask_bits(uint32_t n) {
  return n >= 64 ? ~uint64_t{0} : (uint64_t{1} << n) - 1;
}

/// Fill with the format's black (YUV black is Y=16, Cb=Cr=128, not all zero
/// bytes).
void clear_black(Frame &f) {
  auto b = f.bytes();
  if (f.format().format == PixelFormat::Yuv422_8) {
    for (size_t i = 0; i + 1 < b.size(); i += 2) {
      b[i] = 128;    // U or V
      b[i + 1] = 16; // Y
    }
  } else {
    std::ranges::fill(b, uint8_t{0});
  }
}

uint8_t clamp8(int v) { return static_cast<uint8_t>(std::clamp(v, 0, 255)); }

} // namespace

LivePainter::LivePainter(FrameFormat fmt, video::AxisVideoConfig cfg)
    : m_frame(fmt), m_stride(cfg.stride_bits(fmt)), m_ppc(cfg.ppc),
      m_mask(mask_bits(pixel_bits(fmt.format))) {
  clear_black(m_frame);
}

void LivePainter::push(const video::AxisBeat &b) {
  const FrameFormat &f = m_frame.format();
  if (b.user) {
    m_in_frame = true;
    m_x = m_y = 0;
    ++m_started;
  }
  if (!m_in_frame) {
    return;
  }
  if (m_y < f.height) {
    for (uint32_t k = 0; k < m_ppc && m_x < f.width; ++k, ++m_x) {
      m_frame.set_pixel(
          m_x, m_y, static_cast<uint32_t>((b.data >> (k * m_stride)) & m_mask));
    }
    ++m_version;
  }
  if (b.last) {
    m_x = 0;
    if (m_y < f.height) {
      ++m_y;
    }
  }
}

void to_rgba(const Frame &f, std::vector<uint8_t> &rgba) {
  const FrameFormat &fmt = f.format();
  rgba.resize(size_t{fmt.width} * fmt.height * 4);
  uint8_t *o = rgba.data();
  for (uint32_t y = 0; y < fmt.height; ++y) {
    const uint8_t *p = f.row(y).data();
    switch (fmt.format) {
    case PixelFormat::Raw8:
      for (uint32_t x = 0; x < fmt.width; ++x, o += 4) {
        o[0] = o[1] = o[2] = p[x], o[3] = 255;
      }
      break;
    case PixelFormat::Raw10:
    case PixelFormat::Raw12: {
      const int shift = fmt.format == PixelFormat::Raw10 ? 2 : 4;
      for (uint32_t x = 0; x < fmt.width; ++x, o += 4) {
        const uint8_t *q = p + (2 * size_t{x});
        const uint32_t v = (uint32_t{q[0]} | uint32_t{q[1]} << 8) >> shift;
        o[0] = o[1] = o[2] = static_cast<uint8_t>(std::min<uint32_t>(v, 255));
        o[3] = 255;
      }
      break;
    }
    case PixelFormat::Rgb888:
      for (uint32_t x = 0; x < fmt.width; ++x, o += 4) {
        const uint8_t *q = p + (3 * size_t{x});
        o[0] = q[0];
        o[1] = q[1];
        o[2] = q[2];
        o[3] = 255;
      }
      break;
    case PixelFormat::Yuv422_8:
      for (uint32_t x = 0; x < fmt.width; ++x, o += 4) {
        const uint8_t *pair = p + (4 * size_t{x >> 1}); // U Y0 V Y1
        const int c = int{pair[(x & 1) ? 3 : 1]} - 16;
        const int d = int{pair[0]} - 128;
        const int e = int{pair[2]} - 128;
        o[0] = clamp8((298 * c + 409 * e + 128) >> 8);
        o[1] = clamp8((298 * c - 100 * d - 208 * e + 128) >> 8);
        o[2] = clamp8((298 * c + 516 * d + 128) >> 8);
        o[3] = 255;
      }
      break;
    }
  }
}

} // namespace csi2sim::viewer
