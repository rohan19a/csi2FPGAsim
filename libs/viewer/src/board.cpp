#include "csi2sim/viewer/board.hpp"

namespace csi2sim::viewer {

void Board::publish(const std::function<void(Snapshot &)> &fill) {
  const std::scoped_lock lock(m_mu);
  fill(m_snap);
  ++m_snap.version;
}

bool Board::read_if_newer(Snapshot &out) const {
  const std::scoped_lock lock(m_mu);
  if (m_snap.version == out.version) {
    return false;
  }
  out = m_snap;
  return true;
}

Controls Board::controls() const {
  const std::scoped_lock lock(m_mu);
  return m_ctl;
}

void Board::update_controls(const std::function<void(Controls &)> &f) {
  const std::scoped_lock lock(m_mu);
  f(m_ctl);
  ++m_ctl.generation;
}

} // namespace csi2sim::viewer
