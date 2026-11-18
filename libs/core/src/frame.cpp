#include "csi2sim/frame.hpp"

#include "csi2sim/error.hpp"

#include <cstddef>
#include <string>

namespace csi2sim {

std::string_view to_string(PixelFormat f) {
  switch (f) {
  case PixelFormat::Raw8:
    return "raw8";
  case PixelFormat::Raw10:
    return "raw10";
  case PixelFormat::Raw12:
    return "raw12";
  case PixelFormat::Rgb888:
    return "rgb888";
  case PixelFormat::Yuv422_8:
    return "yuv422";
  }
  return "?";
}

PixelFormat parse_pixel_format(std::string_view s) {
  for (auto f : {PixelFormat::Raw8, PixelFormat::Raw10, PixelFormat::Raw12,
                 PixelFormat::Rgb888, PixelFormat::Yuv422_8}) {
    if (s == to_string(f)) {
      return f;
    }
  }
  throw Error("unknown pixel format '" + std::string(s) +
              "' (expected raw8, raw10, raw12, rgb888, yuv422)");
}

std::string_view ffmpeg_pix_fmt(PixelFormat f) {
  switch (f) {
  case PixelFormat::Raw8:
    return "gray";
  case PixelFormat::Raw10:
    return "gray10le";
  case PixelFormat::Raw12:
    return "gray12le";
  case PixelFormat::Rgb888:
    return "rgb24";
  case PixelFormat::Yuv422_8:
    return "uyvy422";
  }
  return "";
}

uint32_t storage_bytes_per_pixel(PixelFormat f) {
  switch (f) {
  case PixelFormat::Raw8:
    return 1;
  case PixelFormat::Raw10:
  case PixelFormat::Raw12:
  case PixelFormat::Yuv422_8:
    return 2;
  case PixelFormat::Rgb888:
    return 3;
  }
  return 0;
}

uint32_t pixel_bits(PixelFormat f) {
  switch (f) {
  case PixelFormat::Raw8:
    return 8;
  case PixelFormat::Raw10:
    return 10;
  case PixelFormat::Raw12:
    return 12;
  case PixelFormat::Rgb888:
    return 24;
  case PixelFormat::Yuv422_8:
    return 16;
  }
  return 0;
}

uint32_t width_multiple(PixelFormat f) {
  switch (f) {
  case PixelFormat::Raw10:
    return 4;
  case PixelFormat::Raw12:
  case PixelFormat::Yuv422_8:
    return 2;
  default:
    return 1;
  }
}

void FrameFormat::validate() const {
  if (width == 0 || height == 0) {
    throw Error("frame size must be non-zero");
  }
  if (width % width_multiple(format) != 0) {
    throw Error(std::string(to_string(format)) +
                " width must be a multiple of " +
                std::to_string(width_multiple(format)) + ", got " +
                std::to_string(width));
  }
}

Frame::Frame(const FrameFormat &fmt) { reset(fmt); }

void Frame::reset(const FrameFormat &fmt) {
  fmt.validate();
  m_fmt = fmt;
  m_stride = fmt.row_bytes();
  m_data.resize(fmt.frame_bytes());
}

void Frame::read_row(uint32_t y, uint32_t *px) const {
  const uint8_t *p = m_data.data() + y * m_stride;
  const uint32_t w = m_fmt.width;
  switch (m_fmt.format) {
  case PixelFormat::Raw8:
    for (uint32_t x = 0; x < w; ++x) {
      px[x] = p[x];
    }
    return;
  case PixelFormat::Raw10:
  case PixelFormat::Raw12:
    for (uint32_t x = 0; x < w; ++x, p += 2) {
      px[x] = uint32_t{p[0]} | uint32_t{p[1]} << 8;
    }
    return;
  case PixelFormat::Rgb888:
    for (uint32_t x = 0; x < w; ++x, p += 3) {
      px[x] = uint32_t{p[0]} << 16 | uint32_t{p[2]} << 8 | p[1];
    }
    return;
  case PixelFormat::Yuv422_8:
    for (uint32_t x = 0; x < w; x += 2, p += 4) {
      px[x] = uint32_t{p[0]} << 8 | p[1];
      px[x + 1] = uint32_t{p[2]} << 8 | p[3];
    }
    return;
  }
}

void Frame::write_row(uint32_t y, const uint32_t *px) {
  uint8_t *p = m_data.data() + y * m_stride;
  const uint32_t w = m_fmt.width;
  switch (m_fmt.format) {
  case PixelFormat::Raw8:
    for (uint32_t x = 0; x < w; ++x) {
      p[x] = static_cast<uint8_t>(px[x]);
    }
    return;
  case PixelFormat::Raw10:
  case PixelFormat::Raw12: {
    const uint32_t mask = m_fmt.format == PixelFormat::Raw10 ? 0x3FF : 0xFFF;
    for (uint32_t x = 0; x < w; ++x, p += 2) {
      const uint32_t v = px[x] & mask;
      p[0] = static_cast<uint8_t>(v);
      p[1] = static_cast<uint8_t>(v >> 8);
    }
    return;
  }
  case PixelFormat::Rgb888:
    for (uint32_t x = 0; x < w; ++x, p += 3) {
      p[0] = static_cast<uint8_t>(px[x] >> 16);
      p[1] = static_cast<uint8_t>(px[x]);
      p[2] = static_cast<uint8_t>(px[x] >> 8);
    }
    return;
  case PixelFormat::Yuv422_8:
    for (uint32_t x = 0; x < w; x += 2, p += 4) {
      p[0] = static_cast<uint8_t>(px[x] >> 8);
      p[1] = static_cast<uint8_t>(px[x]);
      p[2] = static_cast<uint8_t>(px[x + 1] >> 8);
      p[3] = static_cast<uint8_t>(px[x + 1]);
    }
    return;
  }
}

FrameDiff compare_frames(const Frame &expected, const Frame &actual) {
  if (!(expected.format() == actual.format())) {
    throw Error("compare_frames: format mismatch");
  }
  FrameDiff d;
  const auto &f = expected.format();
  for (uint32_t y = 0; y < f.height; ++y) {
    for (uint32_t x = 0; x < f.width; ++x) {
      const uint32_t e = expected.pixel(x, y), a = actual.pixel(x, y);
      if (e != a) {
        if (d.mismatches++ == 0) {
          d = {1, x, y, e, a};
        }
      }
    }
  }
  return d;
}

} // namespace csi2sim
