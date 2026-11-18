#ifndef CSI2SIM_SIM_SIM_HPP
#define CSI2SIM_SIM_SIM_HPP

// Verilator scheduler (DESIGN §9.1). Header-only: include from testbench
// sources only.

#include "csi2sim/error.hpp"

#include <verilated.h>
#if VM_TRACE_FST
#include <verilated_fst_c.h>
#endif

#include <concepts>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace csi2sim::sim {

struct SimOptions {
  /// FST output path; "" = no trace unless $CSI2SIM_TRACE is set. Needs a TRACE
  /// build.
  std::string trace_path;
  /// Verilator random seed (initial values with --x-initial unique)
  uint64_t seed = 1;
  /// randomise initial register values (catches missing resets)
  bool randomize_reset = true;
};

/// Testbench component. Sim calls, every cycle: drive() on all components,
/// settle, sample() on all components, rising edge.
class Component {
public:
  virtual ~Component() = default;
  /// drive idle values; called once when Sim::reset() starts
  virtual void on_reset() {}
  virtual void drive() {} ///< set DUT inputs for this cycle
  /// observe signals as they are right before the rising edge
  virtual void sample() {}
};

namespace detail {
template <class> inline constexpr bool kAlwaysFalse = false;

template <class Dut> CData &default_clock(Dut &d) {
  if constexpr (requires { d.clk; }) {
    return d.clk;
  } else if constexpr (requires { d.aclk; }) {
    return d.aclk;
  } else if constexpr (requires { d.clock; }) {
    return d.clock;
  } else {
    static_assert(kAlwaysFalse<Dut>,
                  "DUT has no clk/aclk/clock port: pass a clock selector");
  }
}
} // namespace detail

template <class Dut> class Sim {
public:
  /// Clock auto-detected: clk, aclk or clock.
  explicit Sim(SimOptions opts = {})
      : Sim([](Dut &d) -> CData & { return detail::default_clock(d); },
            std::move(opts)) {}

  /// Explicit clock: Sim<Vtop> sim([](Vtop& d) -> CData& { return d.pclk; });
  template <class ClockFn>
    requires std::invocable<ClockFn, Dut &>
  explicit Sim(ClockFn pick_clock, SimOptions opts = {})
      : m_ctx(std::make_unique<VerilatedContext>()) {
    if (opts.trace_path.empty()) {
      if (const char *env = std::getenv("CSI2SIM_TRACE")) {
        opts.trace_path = env;
      }
    }
    m_ctx->randSeed(static_cast<int>(opts.seed));
    m_ctx->randReset(opts.randomize_reset ? 2 : 0);
    if (!opts.trace_path.empty()) {
#if VM_TRACE_FST
      m_ctx->traceEverOn(true);
#else
      throw Error("trace requested (" + opts.trace_path +
                  ") but the testbench was built without TRACE");
#endif
    }
    m_dut = std::make_unique<Dut>(m_ctx.get());
    m_clk = &pick_clock(*m_dut);
#if VM_TRACE_FST
    if (!opts.trace_path.empty()) {
      m_trace = std::make_unique<VerilatedFstC>();
      m_dut->trace(m_trace.get(), 99);
      m_trace->open(opts.trace_path.c_str());
    }
#endif
    *m_clk = 0;
    m_dut->eval();
  }

  ~Sim() {
    m_dut->final();
#if VM_TRACE_FST
    if (m_trace) {
      m_trace->close();
    }
#endif
  }

  Sim(const Sim &) = delete;
  Sim &operator=(const Sim &) = delete;

  Dut &dut() { return *m_dut; }
  VerilatedContext &context() { return *m_ctx; }
  uint64_t cycle() const { return m_cycle; }

  /// Register a component (non-owning; it must outlive the Sim's use of it).
  void add(Component &c) { m_comps.push_back(&c); }

  /// Advance `n` clock cycles.
  void step(uint64_t n = 1) {
    for (uint64_t i = 0; i < n; ++i) {
      for (Component *c : m_comps) {
        c->drive();
      }
      half(0);
      for (Component *c : m_comps) {
        c->sample();
      }
      half(1);
      ++m_cycle;
    }
  }

  /// Step until done() is true (checked before each cycle) or max_cycles
  /// elapse. Returns false on timeout.
  template <class Pred> bool run_until(Pred done, uint64_t max_cycles) {
    for (uint64_t i = 0; i < max_cycles; ++i) {
      if (done()) {
        return true;
      }
      step();
    }
    return done();
  }

  /// Hold `rst` asserted for `cycles` with all components idle (on_reset), then
  /// release.
  void reset(CData &rst, bool active_low, uint32_t cycles = 10) {
    for (Component *c : m_comps) {
      c->on_reset();
    }
    rst = active_low ? 0 : 1;
    for (uint32_t i = 0; i < cycles; ++i) {
      half(0);
      half(1);
      ++m_cycle;
    }
    rst = active_low ? 1 : 0;
  }

private:
  void half(uint8_t level) {
    *m_clk = level;
    m_dut->eval();
#if VM_TRACE_FST
    if (m_trace) {
      m_trace->dump(m_ctx->time());
    }
#endif
    m_ctx->timeInc(1);
  }

  std::unique_ptr<VerilatedContext> m_ctx;
  std::unique_ptr<Dut> m_dut;
  CData *m_clk = nullptr;
#if VM_TRACE_FST
  std::unique_ptr<VerilatedFstC> m_trace;
#endif
  std::vector<Component *> m_comps;
  uint64_t m_cycle = 0;
};

} // namespace csi2sim::sim

#endif // CSI2SIM_SIM_SIM_HPP
