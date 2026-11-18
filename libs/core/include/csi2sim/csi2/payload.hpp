#ifndef CSI2SIM_CSI2_PAYLOAD_HPP
#define CSI2SIM_CSI2_PAYLOAD_HPP

#include "csi2sim/frame.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace csi2sim::csi2 {

/// Long-packet payload size (= WC) of one line of `width` pixels (DESIGN §6.2).
size_t payload_size(PixelFormat, uint32_t width);

/// Pack line y of `frame` into CSI-2 wire order. out.size() must equal
/// payload_size().
void pack_line(const Frame &frame, uint32_t y, std::span<uint8_t> out);

/// Inverse of pack_line. in.size() must equal payload_size().
void unpack_line(std::span<const uint8_t> in, Frame &frame, uint32_t y);

} // namespace csi2sim::csi2

#endif // CSI2SIM_CSI2_PAYLOAD_HPP
