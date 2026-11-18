#ifndef CSI2SIM_VIEWER_IMAGE_HPP
#define CSI2SIM_VIEWER_IMAGE_HPP

// Picture helpers for the viewer (DESIGN §15.3). Pure C++.

#include "csi2sim/frame.hpp"
#include "csi2sim/video/axis_video.hpp"

#include <cstdint>
#include <vector>

namespace csi2sim::viewer {

/// Paints accepted AXIS beats into a frame as they arrive, so a panel can show
/// a frame scanning in. Unlike FrameAssembler it never buffers: pixels land
/// immediately, and the previous frame's pixels stay visible below the current
/// line.
class LivePainter {
public:
  LivePainter(FrameFormat fmt, video::AxisVideoConfig cfg);

  void push(const video::AxisBeat &beat); ///< one accepted beat

  const Frame &frame() const { return m_frame; }
  uint32_t line() const { return m_y; }                 ///< line being painted
  uint64_t frames_started() const { return m_started; } ///< tuser count
  uint64_t version() const { return m_version; } ///< bumps on every pixel write

private:
  Frame m_frame;
  uint32_t m_stride, m_ppc, m_x = 0, m_y = 0;
  uint64_t m_mask;
  bool m_in_frame = false;
  uint64_t m_started = 0, m_version = 0;
};

/// Frame → 8-bit RGBA (R,G,B,A byte order), resizing `rgba` to width*height*4.
/// RAW: the top 8 significant bits as gray. YUV422: BT.601 limited range,
/// chroma shared by each pixel pair. RGB888: as is.
void to_rgba(const Frame &f, std::vector<uint8_t> &rgba);

} // namespace csi2sim::viewer

#endif // CSI2SIM_VIEWER_IMAGE_HPP
