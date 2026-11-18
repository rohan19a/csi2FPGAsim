#ifndef CSI2SIM_CSI2SIM_HPP
#define CSI2SIM_CSI2SIM_HPP

// Umbrella header for the core layer (no Verilator dependency).
// Testbenches additionally include the csi2sim/sim/*.hpp headers they use.

#include "csi2sim/csi2/decoder.hpp"
#include "csi2sim/csi2/encoder.hpp"
#include "csi2sim/csi2/packet.hpp"
#include "csi2sim/csi2/payload.hpp"
#include "csi2sim/error.hpp"
#include "csi2sim/frame.hpp"
#include "csi2sim/io/frame_io.hpp"
#include "csi2sim/phy/ppi.hpp"
#include "csi2sim/rng.hpp"
#include "csi2sim/video/axis_video.hpp"

#endif // CSI2SIM_CSI2SIM_HPP
