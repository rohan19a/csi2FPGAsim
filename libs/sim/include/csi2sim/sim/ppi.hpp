#ifndef CSI2SIM_SIM_PPI_HPP
#define CSI2SIM_SIM_PPI_HPP

// D-PHY PPI source/sink components (DESIGN §9.3).

#include <cstddef>

#include "csi2sim/phy/ppi.hpp"
#include "csi2sim/sim/ports.hpp"
#include "csi2sim/sim/sim.hpp"

namespace csi2sim::sim {

/// Drives CSI-2 packets, lane-distributed, onto a DUT's PPI input ports.
template <class TData> class PpiSource : public Component {
public:
  PpiSource(io::FrameSource &src, csi2::Encoder &enc, PpiPorts<TData> ports,
            phy::PpiConfig cfg)
      : m_tx(src, enc, cfg), m_ports(ports) {
    if (std::size_t{cfg.lanes} > sizeof(TData)) { // one byte per lane
      throw Error("PpiSource: data port narrower than 8 * lanes bits");
    }
  }

  void on_reset() override { write({}); }
  void drive() override { write(m_tx.next()); }

  bool done() const { return m_tx.done(); }
  uint64_t frames_sent() const { return m_tx.frames_sent(); }

private:
  void write(const phy::PpiCycle &c) {
    m_ports.data = static_cast<TData>(c.data);
    m_ports.valid = c.valid;
    m_ports.active = c.active;
    m_ports.sync = c.sync;
  }
  phy::PpiTransmitter m_tx;
  PpiPorts<TData> m_ports;
};

/// Observes PPI-style output ports, merges lanes into bursts and feeds a
/// Decoder.
template <class TData> class PpiSink : public Component {
public:
  PpiSink(PpiPorts<TData> ports, csi2::Decoder &dec, uint8_t lanes)
      : m_rx(dec, lanes), m_ports(ports) {}

  void sample() override {
    m_rx.push({static_cast<uint32_t>(m_ports.data), m_ports.valid,
               m_ports.active, m_ports.sync});
  }
  const phy::PpiReceiverStats &stats() const { return m_rx.stats(); }

private:
  phy::PpiReceiver m_rx;
  PpiPorts<TData> m_ports;
};

} // namespace csi2sim::sim

#endif // CSI2SIM_SIM_PPI_HPP
