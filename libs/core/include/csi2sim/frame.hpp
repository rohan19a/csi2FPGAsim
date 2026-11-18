#ifndef CSI2SIM_FRAME_HPP
#define CSI2SIM_FRAME_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace csi2sim {

/// Pixel formats. Storage layout of each equals an ffmpeg rawvideo pix_fmt
/// (DESIGN §5.1).
enum class PixelFormat : uint8_t { Raw8, Raw10, Raw12, Rgb888, Yuv422_8 };

std::string_view to_string(PixelFormat);
/// "raw8|raw10|raw12|rgb888|yuv422"; throws
PixelFormat parse_pixel_format(std::string_view);
std::string_view ffmpeg_pix_fmt(PixelFormat);
uint32_t storage_bytes_per_pixel(PixelFormat);
/// significant bits of the AXIS pixel value (DESIGN §5.2)
uint32_t pixel_bits(PixelFormat);
uint32_t width_multiple(PixelFormat);

struct FrameFormat {
  uint32_t width = 0;
  uint32_t height = 0;
  PixelFormat format = PixelFormat::Yuv422_8;

  size_t row_bytes() const {
    return size_t{width} * storage_bytes_per_pixel(format);
  }
  size_t frame_bytes() const { return row_bytes() * height; }
  void
  validate() const; ///< throws Error on zero size or width constraint violation
  bool operator==(const FrameFormat &) const = default;
};

class Frame {
public:
  Frame() = default;
  explicit Frame(const FrameFormat &fmt);

  const FrameFormat &format() const { return m_fmt; }
  /// Re-shape (keeps capacity). Contents unspecified afterwards.
  void reset(const FrameFormat &fmt);

  std::span<uint8_t> bytes() { return m_data; }
  std::span<const uint8_t> bytes() const { return m_data; }
  std::span<uint8_t> row(uint32_t y) {
    return {m_data.data() + y * m_stride, m_stride};
  }
  std::span<const uint8_t> row(uint32_t y) const {
    return {m_data.data() + y * m_stride, m_stride};
  }

  /// AXI4-Stream packed pixel value (DESIGN §5.2).
  uint32_t pixel(uint32_t x, uint32_t y) const;
  void set_pixel(uint32_t x, uint32_t y, uint32_t value);

  /// Whole-row conversions to/from AXIS-packed pixel values (width entries).
  /// Same result as pixel()/set_pixel() per x, but with the format dispatch
  /// hoisted out of the loop.
  void read_row(uint32_t y, uint32_t *px) const;
  void write_row(uint32_t y, const uint32_t *px);

private:
  FrameFormat m_fmt{};
  /// cached m_fmt.row_bytes(): keeps pixel()/set_pixel() call-free
  size_t m_stride = 0;
  std::vector<uint8_t> m_data;
};

struct FrameDiff {
  uint64_t mismatches = 0;
  uint32_t first_x = 0, first_y = 0;
  uint32_t expected = 0, actual = 0;
  explicit operator bool() const {
    return mismatches != 0;
  } ///< true = frames differ
};

/// Pixel-by-pixel compare. Throws Error if formats differ.
FrameDiff compare_frames(const Frame &expected, const Frame &actual);

// ---- inline hot-path implementations ----------------------------------------

inline uint32_t Frame::pixel(uint32_t x, uint32_t y) const {
  const uint8_t *p = m_data.data() + y * m_stride;
  switch (m_fmt.format) {
  case PixelFormat::Raw8:
    return p[x];
  case PixelFormat::Raw10:
  case PixelFormat::Raw12: {
    const uint8_t *q = p + (2 * size_t{x});
    return uint32_t{q[0]} | uint32_t{q[1]} << 8;
  }
  case PixelFormat::Rgb888: {
    const uint8_t *px = p + (3 * size_t{x}); // stored R,G,B -> {R,B,G}
    return uint32_t{px[0]} << 16 | uint32_t{px[2]} << 8 | px[1];
  }
  case PixelFormat::Yuv422_8: {
    const uint8_t *pair = p + (4 * size_t{x >> 1}); // U0 Y0 V0 Y1
    const uint32_t c = (x & 1) ? pair[2] : pair[0];
    const uint32_t luma = (x & 1) ? pair[3] : pair[1];
    return c << 8 | luma;
  }
  }
  return 0;
}

inline void Frame::set_pixel(uint32_t x, uint32_t y, uint32_t v) {
  uint8_t *p = m_data.data() + y * m_stride;
  switch (m_fmt.format) {
  case PixelFormat::Raw8:
    p[x] = static_cast<uint8_t>(v);
    return;
  case PixelFormat::Raw10:
  case PixelFormat::Raw12: {
    const uint32_t mask = m_fmt.format == PixelFormat::Raw10 ? 0x3FF : 0xFFF;
    v &= mask;
    uint8_t *q = p + (2 * size_t{x});
    q[0] = static_cast<uint8_t>(v);
    q[1] = static_cast<uint8_t>(v >> 8);
    return;
  }
  case PixelFormat::Rgb888: {
    uint8_t *px = p + (3 * size_t{x});
    px[0] = static_cast<uint8_t>(v >> 16); // R
    px[1] = static_cast<uint8_t>(v);       // G
    px[2] = static_cast<uint8_t>(v >> 8);  // B
    return;
  }
  case PixelFormat::Yuv422_8: {
    uint8_t *pair = p + (4 * size_t{x >> 1});
    pair[(x & 1) ? 2 : 0] = static_cast<uint8_t>(v >> 8);
    pair[(x & 1) ? 3 : 1] = static_cast<uint8_t>(v);
    return;
  }
  }
}

} // namespace csi2sim

#endif // CSI2SIM_FRAME_HPP
