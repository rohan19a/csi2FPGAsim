#ifndef CSI2SIM_ERROR_HPP
#define CSI2SIM_ERROR_HPP

#include <stdexcept>
#include <string>

namespace csi2sim {

/// Thrown for setup, configuration and I/O failures. Hot paths never throw.
class Error : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

} // namespace csi2sim

#endif // CSI2SIM_ERROR_HPP
