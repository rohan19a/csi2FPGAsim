#include "csi2sim/csi2/payload.hpp"

#include <cassert>
#include <cstddef>
#include <cstring>

namespace csi2sim::csi2 {

size_t payload_size(PixelFormat f, uint32_t w) {
  switch (f) {
  case PixelFormat::Raw8:
    return w;
  case PixelFormat::Raw10:
    return size_t{w} * 5 / 4;
  case PixelFormat::Raw12:
    return size_t{w} * 3 / 2;
  case PixelFormat::Rgb888:
    return size_t{w} * 3;
  case PixelFormat::Yuv422_8:
    return size_t{w} * 2;
  }
  return 0;
}

namespace {
inline uint16_t load16(const uint8_t *p) {
  return static_cast<uint16_t>(p[0] | p[1] << 8);
}
inline void store16(uint8_t *p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}
} // namespace

void pack_line(const Frame &frame, uint32_t y, std::span<uint8_t> out) {
  const auto &fmt = frame.format();
  assert(out.size() == payload_size(fmt.format, fmt.width));
  const uint8_t *in = frame.row(y).data();
  uint8_t *o = out.data();
  const uint32_t w = fmt.width;

  switch (fmt.format) {
  case PixelFormat::Raw8:
  case PixelFormat::Yuv422_8:
    std::memcpy(o, in, out.size());
    return;
  case PixelFormat::Raw10:
    for (uint32_t x = 0; x < w; x += 4, in += 8, o += 5) {
      const uint32_t p0 = load16(in), p1 = load16(in + 2), p2 = load16(in + 4),
                     p3 = load16(in + 6);
      o[0] = static_cast<uint8_t>(p0 >> 2);
      o[1] = static_cast<uint8_t>(p1 >> 2);
      o[2] = static_cast<uint8_t>(p2 >> 2);
      o[3] = static_cast<uint8_t>(p3 >> 2);
      o[4] = static_cast<uint8_t>((p3 & 3) << 6 | (p2 & 3) << 4 |
                                  (p1 & 3) << 2 | (p0 & 3));
    }
    return;
  case PixelFormat::Raw12:
    for (uint32_t x = 0; x < w; x += 2, in += 4, o += 3) {
      const uint32_t p0 = load16(in), p1 = load16(in + 2);
      o[0] = static_cast<uint8_t>(p0 >> 4);
      o[1] = static_cast<uint8_t>(p1 >> 4);
      o[2] = static_cast<uint8_t>((p1 & 0xF) << 4 | (p0 & 0xF));
    }
    return;
  case PixelFormat::Rgb888:
    for (uint32_t x = 0; x < w; ++x, in += 3, o += 3) {
      o[0] = in[2]; // B
      o[1] = in[1]; // G
      o[2] = in[0]; // R
    }
    return;
  }
}

void unpack_line(std::span<const uint8_t> in_span, Frame &frame, uint32_t y) {
  const auto &fmt = frame.format();
  assert(in_span.size() == payload_size(fmt.format, fmt.width));
  const uint8_t *in = in_span.data();
  uint8_t *o = frame.row(y).data();
  const uint32_t w = fmt.width;

  switch (fmt.format) {
  case PixelFormat::Raw8:
  case PixelFormat::Yuv422_8:
    std::memcpy(o, in, in_span.size());
    return;
  case PixelFormat::Raw10:
    for (uint32_t x = 0; x < w; x += 4, in += 5, o += 8) {
      const uint32_t lsb = in[4];
      for (unsigned k = 0; k < 4; ++k) {
        store16(o + (2 * size_t{k}),
                uint32_t{in[k]} << 2 | (lsb >> (2 * k) & 3));
      }
    }
    return;
  case PixelFormat::Raw12:
    for (uint32_t x = 0; x < w; x += 2, in += 3, o += 4) {
      store16(o, uint32_t{in[0]} << 4 | (in[2] & 0xF));
      store16(o + 2, uint32_t{in[1]} << 4 | (in[2] >> 4));
    }
    return;
  case PixelFormat::Rgb888:
    for (uint32_t x = 0; x < w; ++x, in += 3, o += 3) {
      o[0] = in[2];
      o[1] = in[1];
      o[2] = in[0];
    }
    return;
  }
}

} // namespace csi2sim::csi2
