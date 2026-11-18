#ifndef CSI2SIM_SIM_PORTS_HPP
#define CSI2SIM_SIM_PORTS_HPP

// References to Verilator port members (DESIGN §9.2). TData is whatever
// integral type Verilator chose for the data port (CData/SData/IData/QData).

#include <verilated.h>

#include <type_traits>

namespace csi2sim::sim {

template <class TData> struct AxisPorts {
  static_assert(std::is_integral_v<TData>,
                "tdata wider than 64 bits (VlWide) is not supported in v1");
  TData &tdata;
  CData &tvalid;
  CData &tready;
  CData &tuser;
  CData &tlast;
};

template <class TData> struct PpiPorts {
  static_assert(std::is_integral_v<TData>, "PPI data must be <= 64 bits");
  TData &data;   ///< lane i in bits [8i+7:8i]
  CData &valid;  ///< RxValidHS, bit per lane
  CData &active; ///< RxActiveHS
  CData &sync;   ///< RxSyncHS
};

template <class TData>
AxisPorts<TData> axis_ports(TData &tdata, CData &tvalid, CData &tready,
                            CData &tuser, CData &tlast) {
  return {tdata, tvalid, tready, tuser, tlast};
}

template <class TData>
PpiPorts<TData> ppi_ports(TData &data, CData &valid, CData &active,
                          CData &sync) {
  return {data, valid, active, sync};
}

} // namespace csi2sim::sim

#endif // CSI2SIM_SIM_PORTS_HPP
