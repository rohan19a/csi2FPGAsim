# csi2sim

Feed real video into Verilog fast. csi2sim decodes MP4 (or raw frames) with ffmpeg and
drives it into a **Verilator** model, either as:

- **MIPI CSI-2 at the D-PHY PPI level**: per-lane bytes with sync/valid/active, real packet
  headers, ECC and CRC. Use this for building a CSI-2 receiver.
- **AXI4-Stream video**: `tuser` = start of frame, `tlast` = end of line. This is what
  AMD's CSI-2 RX Subsystem outputs. Use this for building the processing logic behind it.

It also collects the DUT's output back into frames, checks protocols, compares against
golden frames, and writes PNG/MP4 you can watch. Pure C++20, no Python.

Measured on an M1, 1080p YUV422 at 1 pixel/clock through a small filter: **~10 M
cycles/s, ~0.2 s per frame**.

Design and rationale: [docs/DESIGN.md](docs/DESIGN.md). Every change to the design is
logged in its Amendments section.

![csi2sim architecture](docs/architecture.png)

## Requirements

C++20 compiler, CMake ≥ 3.20, Verilator 5, ffmpeg/ffprobe on PATH (only for video I/O).
SDL3 for the viewer (optional; without it the viewer is skipped). clang-format and
clang-tidy for development (optional).

```sh
brew install verilator ffmpeg cmake ninja sdl3 llvm
```

## Build and test

```sh
cmake -S . -B build -G Ninja
cmake --build build
cd build && ctest            # unit tests, Verilator examples, viewer, CLI round-trip
```

Every executable lands in `build/bin/`.

Build with waveform support and dump a trace:

```sh
cmake -S . -B build-trace -G Ninja -DCSI2SIM_EXAMPLES_TRACE=ON && cmake --build build-trace
CSI2SIM_TRACE=wave.fst build-trace/bin/tb_axis_invert -tc="passthrough*"
surfer wave.fst
```

Run the AXIS example on your own clip and watch the result:

```sh
CSI2SIM_VIDEO=clip.mp4 CSI2SIM_OUT=inverted.mp4 build/bin/tb_axis_invert -tc="real video"
```

## Viewer

A live window showing the whole camera path: the frame the camera produces, the CSI-2
lanes and packets carrying it, the AXI4-Stream video going into your RTL, and what comes
out, checked against a reference model.

```sh
build/bin/view_axis_invert                          # scrolling colour bars
build/bin/view_axis_invert clip.mp4 --lanes 4 --ready 0.8
build/bin/view_axis_invert clip.mp4 --out inverted.mp4
build/bin/view_axis_invert --help
```

- **Panels:** 1 camera source → 2 into your RTL (`s_axis`) → 3 RTL output (`m_axis`), with
  a yellow marker on the line being transferred. Below: per-lane PPI waveform, the packet
  log (type, WC, ECC, CRC), both AXIS ports, and every error counter. Hover the `(?)`
  marks for what each stage is in real hardware.
- **Controls:** Space run/pause, Right arrow step one output frame, `.` step one cycle,
  "Limit speed" to slow down until lines visibly scan in, and checkboxes for DUT inputs
  (here `invert_en`, applied at the next frame boundary). When paused, scroll the mouse
  wheel over a waveform to go back in time.
- The CSI-2 receiver is a C++ model standing in for AMD's MIPI CSI-2 RX Subsystem, as on
  the KV260. Only your AXIS logic is RTL. Details: DESIGN §15.
- `--headless N` runs without a window and exits 1 on any error (it's a CTest test).

For your own RTL, copy `examples/axis_invert/view_axis_invert.cpp`, change the `Traits` struct
(DUT type, its two AXIS ports, reset, optional knobs and reference model), and add it the
same way in CMake with `STANDALONE` plus `target_link_libraries(... csi2sim::viewer)`.

## Writing a testbench

CMake, in your project:

```cmake
add_subdirectory(path/to/csi2sim csi2sim)
csi2sim_add_testbench(tb_my_filter
    TOP my_filter
    RTL rtl/my_filter.sv
    SOURCES tb/tb_my_filter.cpp
    PARAMS DATA_W=16)          # optional: INCLUDE_DIRS, DEPENDS, VERILATOR_ARGS, TRACE
```

C++ (doctest is built in):

```cpp
#include "Vmy_filter.h"
#include "csi2sim/csi2sim.hpp"
#include "csi2sim/sim/axis_video.hpp"

#include <doctest.h>

using namespace csi2sim;

TEST_CASE("my_filter on a real clip") {
  // Relative paths resolve against the working directory; ctest runs
  // testbenches in the build directory, so prefer absolute paths (or an env var
  // like CSI2SIM_VIDEO).
  io::FfmpegSource src("clip.mp4", {320, 180, PixelFormat::Yuv422_8},
                       {.max_frames = 10});

  sim::Sim<Vmy_filter> s; // clock found automatically: clk/aclk/clock
  auto &d = s.dut();
  // Random input gaps and random backpressure.
  sim::AxisVideoSource tx(src,
                          sim::axis_ports(d.s_axis_tdata, d.s_axis_tvalid,
                                          d.s_axis_tready, d.s_axis_tuser,
                                          d.s_axis_tlast),
                          {.valid_probability = 0.8});
  sim::AxisVideoSink rx(sim::axis_ports(d.m_axis_tdata, d.m_axis_tvalid,
                                        d.m_axis_tready, d.m_axis_tuser,
                                        d.m_axis_tlast),
                        src.format(), {.valid_probability = 0.7});
  s.add(tx);
  s.add(rx);
  s.reset(d.aresetn, /*active_low=*/true);

  REQUIRE(s.run_until([&] { return rx.frames_ready() == 10; }, 50'000'000));
  CHECK(rx.stats().errors() == 0); // framing + AXI hold-rule violations

  io::FfmpegSink out("out.mp4", src.format());
  Frame f;
  while (rx.pop_frame(f)) {
    out.write(f); // or compare_frames(golden, f)
  }
}
```

For CSI-2 at the PPI level, use `sim::PpiSource` / `sim::PpiSink` with `csi2::Encoder`,
`csi2::Decoder` and `phy::PpiConfig` (lanes, inter-burst gaps, per-lane skew). See
[examples/ppi_loopback](examples/ppi_loopback/tb_ppi_loopback.cpp).

### Cycle semantics

Every cycle, `Sim` does the following:
1. Calls `drive()` on all components.
2. Evaluates with the clock low.
3. Calls `sample()` on all components. This is where handshakes are observed, exactly as
   they are at the edge.
4. Raises the clock.

`reset()` holds every component idle, so no beats leak into a DUT that is held in reset.

### Error injection

`csi2::Encoder` takes a fixed schedule of faults: header bit flips (corrected by ECC),
double flips (uncorrectable), payload flips (CRC error), truncated packets, and dropped
FS/FE/line packets. `csi2::DecoderStats` counts each kind of error separately, so a test
can assert exactly the error it expects.

## Command-line tool

```sh
build/bin/csi2sim probe  -i clip.mp4
build/bin/csi2sim encode -i clip.mp4 -o clip.csi2 --format raw10 --size 640x360 --line-sync
build/bin/csi2sim decode -i clip.csi2 -o check.mp4 --format raw10 --size 640x360
build/bin/csi2sim encode -i clip.mp4 -o lanes.hex --format yuv422 --size 64x8 --frames 1 --hex --lanes 2
```

`--hex` writes one `$readmemh` word per PPI cycle, so simulators without C++ integration
(e.g. Icarus) can replay a stream.

## Pixel formats

| Format | CSI-2 DT | AXIS pixel (UG934) |
|---|---|---|
| `raw8` / `raw10` / `raw12` | 0x2A / 0x2B / 0x2C | sample |
| `rgb888` | 0x24 | `{R, B, G}` |
| `yuv422` (8-bit) | 0x1E | `{Cb/Cr, Y}` |

RAW formats from video use the luma channel. Bayer mosaics aren't generated.

## Development

Layout (details in DESIGN §3): one directory per CMake target.

| Path | Target | What |
|---|---|---|
| `libs/core` | `csi2sim::core` | frames, video I/O, CSI-2, PPI, AXIS beat logic; no Verilator |
| `libs/sim` | `csi2sim::sim` | header-only Verilator scheduler and port components |
| `libs/viewer` | `csi2sim::viewer_model`, `csi2sim::viewer` | the viewer's pure model, and its SDL3 window |
| `apps/cli` | `csi2sim` | the command-line tool |
| `examples/<design>` | `tb_*`, `view_*` | RTL plus its testbenches and viewers |
| `third_party` | | vendored doctest and Dear ImGui, never reformatted |

Conventions (DESIGN §4) follow Jason Turner's C++ coding standards: stock LLVM
clang-format with braces on every block, `m_` private members, include guards, and the
`-Wall -Wextra -Wshadow -Wnon-virtual-dtor -Wpedantic` warning set. Warnings are errors in
top-level builds.

```sh
git config core.hooksPath scripts/git-hooks    # once per clone: reject unformatted commits
git clang-format                               # format what you've staged (when the hook complains)

cmake --build build --target format            # reformat every first-party file
cmake --build build --target check-format      # CI check: fails on any difference

run-clang-tidy -p build 'libs/|apps/|examples/'    # static analysis (.clang-tidy), on demand
cmake -S . -B build-tidy -DCSI2SIM_ENABLE_CLANG_TIDY=ON    # ...or during every compile
```

On macOS, add `-extra-arg=-isysroot$(xcrun --show-sdk-path)` to the `run-clang-tidy`
line. The in-build option does that for you.

Coverage (Clang):

```sh
cmake -S . -B build-cov -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCSI2SIM_ENABLE_COVERAGE=ON
cmake --build build-cov && cd build-cov
LLVM_PROFILE_FILE="$PWD/prof/%p.profraw" ctest
xcrun llvm-profdata merge -o cov.profdata prof/*.profraw
xcrun llvm-cov report bin/csi2sim_core_tests -object bin/csi2sim_viewer_tests \
    -object bin/csi2sim -object bin/tb_axis_invert -instr-profile=cov.profdata \
    -ignore-filename-regex='third_party|/opt/homebrew|verilator|tests/'
```

## Limitations (v1)

- Verilator only. Single clock domain.
- AXIS `tdata` ≤ 64 bits.
- CSI-2 v1.3 headers: no VCX, C-PHY, or compression.
- The PPI model is digital only: no LP/HS electrical states.
- AXIS pixel packing follows UG934. Check it against AMD PG232 for your exact data type
  before hardware bring-up.
