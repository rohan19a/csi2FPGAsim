# csi2sim — Design

| | |
|---|---|
| Status | v1 implemented (M0–M9 complete; M8 viewer added by amendment 13, M9 cleanup by amendments 17–18) |
| Created | 2026-11-17 |
| Last amended | 2026-12-11 (see [Amendments](#amendments)) |

## 1. Purpose

csi2sim is a standalone C++ library and toolset that feeds **real video** (MP4 or raw
frames, decoded by ffmpeg) into a **Verilator-simulated** RTL design as either:

- a **MIPI CSI-2 stream at the D-PHY PPI level** (per-lane bytes, as a D-PHY RX
  hard block would deliver them), for designing/testing a CSI-2 receiver; or
- an **AXI4-Stream video stream** (as AMD's MIPI CSI-2 RX Subsystem would deliver
  it), for designing/testing the image-processing logic behind the receiver.

It also collects the DUT's output back into frames, checks protocols, compares against
golden frames, and writes results back to PNG/MP4 so you can look at them.

### Goals (in priority order)

1. **Speed.** The testbench must cost almost nothing next to Verilator's `eval()`.
   No Python, no per-cycle allocation, no per-cycle syscalls.
2. **Correct protocol modelling.** CSI-2 packet format, ECC, CRC, pixel packing, and
   lane distribution are bit-exact to the spec; AXI-Stream handshakes are legal.
3. **Deterministic.** Every random choice comes from a seeded RNG; same seed → same
   cycle-by-cycle stimulus.
4. **Small surface.** A testbench for a new module is ~30 lines of C++ plus 5 lines of CMake.

### Non-goals (v1)

- D-PHY electrical / LP-mode signalling / bit-level serial lanes.
- Multiple clock domains (PPI byte clock and video clock are the same clock in v1).
- Simulators other than Verilator (Icarus etc. can still consume `csi2sim encode` files).
- CSI-2 v2+ features: extended virtual channels (VCX), C-PHY, compression, scrambling.
- Bayer mosaic generation from colour video (RAW formats come from luma).

## 2. Architecture

Three layers, one library each (`libs/core`, `libs/sim`, `libs/viewer`; §3). Lower
layers never depend on higher ones. The optional viewer (§15, amendment 13) sits beside
`sim`: its model half depends only on the core, its window adds SDL3/Dear ImGui, and only
the header-only `VideoPipeline` needs Verilator.

![csi2sim architecture: executables, libs/viewer, libs/sim and libs/core with their modules and dependencies](architecture.png)

The diagram (amendment 19) shows every CMake target, the modules inside it, and the include
dependencies between them; orange boxes are outside csi2sim. It is drawn by
`docs/architecture.py` (§3), which writes `architecture.svg` and `architecture.png`.
Edit the script and re-run it whenever a module or dependency changes.

- **Executables** sit on top. The CLI and the core tests use `csi2sim::core`, the
  testbenches use `csi2sim::sim`, and `view_axis_invert` uses the viewer window plus the
  header-only `VideoPipeline`.
- **`csi2sim::sim`** wraps the core's pure models (`video/`, `phy/`) as `Component`s bound
  to DUT ports. The Verilator dependency starts here: anything that includes it (the
  testbenches, `video_pipeline.hpp`) needs `verilated.h`.
- **`csi2sim::viewer_model`** is GUI-free and Verilator-free; only `viewer.cpp` touches
  SDL3 and Dear ImGui.
- **`csi2sim::core`** reaches outside the process only through `detail/subprocess`
  (ffmpeg/ffprobe).

Why the split between "pure logic" and "port binding": all protocol behaviour (beat
generation, lane distribution, reassembly) is plain C++ that takes and returns small
structs. It's unit-tested without Verilator, and the `sim/` wrappers are 20-line adapters
that copy those structs to/from DUT port references.

### Data flow

```
 MP4 ─ffmpeg─► FrameSource ─► Frame ─┬─► BeatGenerator ─► AxisVideoSource ─► DUT ─► AxisVideoSink ─► FrameAssembler ─► Frame ─► compare / FrameSink(ffmpeg) ─► PNG/MP4
 raw ───────►                        └─► Encoder ─► PpiTransmitter ─► PpiSource ─► DUT ─► PpiSink ─► PpiReceiver ─► Decoder ─► Frame
```

## 3. Repository layout (amendment 17)

One directory per CMake target. Each library has its own `include/`, `src/`, `tests/` and
`CMakeLists.txt`, so what a target exposes, what it builds from and how it is tested sit
together. Public include paths all start with `csi2sim/`.

```
csi2sim/
  CMakeLists.txt                  project, options, add_subdirectory() of everything below
  cmake/
    Csi2simTestbench.cmake        csi2sim_add_testbench()
    CompilerWarnings.cmake        csi2sim_set_warnings(<target>)          (§4)
    StaticAnalysis.cmake          clang-tidy / cppcheck build integration (§4)
    Coverage.cmake                CSI2SIM_ENABLE_COVERAGE                 (§4)
    Format.cmake                  `format` / `check-format` targets       (§4)
  .clang-format  .clang-format-ignore  .clang-tidy  .editorconfig  .gitignore  README.md
  docs/
    DESIGN.md                     this file
    architecture.py               draws the §2 diagram: architecture.svg + architecture.png
  scripts/git-hooks/pre-commit    rejects commits whose staged C++ is not clang-format clean
  libs/
    core/                         target csi2sim::core  (static; no Verilator, no GUI)
      include/csi2sim/
        csi2sim.hpp               umbrella include for the core layer
        error.hpp                 csi2sim::Error
        rng.hpp                   Rng (xoshiro256**), Bernoulli threshold helper
        frame.hpp                 PixelFormat, FrameFormat, Frame, compare_frames()
        io/frame_io.hpp           FrameSource/FrameSink + Pattern/RawFile/Ffmpeg/Memory impls
        csi2/packet.hpp           DataType, PacketHeader, ecc(), crc16(), header (de)serialise
        csi2/payload.hpp          pack_line()/unpack_line(), payload_size()
        csi2/encoder.hpp          EncoderConfig, Fault, EncodedFrame, Encoder
        csi2/decoder.hpp          DecoderStats, Decoder
        phy/ppi.hpp               PpiConfig, PpiCycle, PpiTransmitter, PpiReceiver
        video/axis_video.hpp      AxisVideoConfig, AxisBeat, BeatGenerator, FrameAssembler
      src/                        one .cpp per header, same subfolders; detail/subprocess.{hpp,cpp}
      tests/                      doctest unit tests (csi2sim_core_tests)
    sim/                          target csi2sim::sim  (header-only; needs verilated.h)
      include/csi2sim/sim/
        sim.hpp                   SimOptions, Component, Sim<Dut>
        ports.hpp                 AxisPorts, PpiPorts
        axis_video.hpp            AxisVideoSource<TData>, AxisVideoSink<TData>
        ppi.hpp                   PpiSource<TData>, PpiSink<TData>
    viewer/                       targets csi2sim::viewer_model (pure C++) and csi2sim::viewer (SDL3 + ImGui)
      include/csi2sim/viewer/
        board.hpp                 Snapshot, Controls, Board (GUI ↔ sim thread exchange)
        pipeline.hpp              Pipeline interface, PipelineConfig, Knob, RepeatSource,
                                  inspect_packet(), run_headless()
        image.hpp                 LivePainter, to_rgba()
        video_pipeline.hpp        VideoPipeline<Traits> (header-only; needs csi2sim::sim)
        viewer.hpp                ViewerOptions, run(), run_cli()   (csi2sim::viewer only)
      src/                        board, image, pipeline (model) and viewer.cpp (GUI)
      tests/                      model unit tests, no SDL (csi2sim_viewer_tests)
  apps/cli/                       the `csi2sim` command-line tool, and its round-trip test script
  examples/                       one folder per RTL design
    axis_invert/                  rtl/, tb_axis_invert.cpp (doctest), view_axis_invert.cpp (GUI)
    ppi_loopback/                 rtl/, tb_ppi_loopback.cpp
  third_party/                    vendored code, never reformatted or linted
    .clang-format                 DisableFormat (for editors that ignore .clang-format-ignore)
    CMakeLists.txt                targets csi2sim::doctest, csi2sim::doctest_main, csi2sim_imgui
    doctest/                      doctest 2.4.11 (MIT) + doctest_main.cpp
    imgui/                        Dear ImGui v1.91.9b + SDL3/SDL_Renderer3 backends (MIT)
```

Top-level builds put every executable in `build/bin/` (testbenches, viewers, the CLI).

## 4. Conventions (amendment 18)

Based on Jason Turner's "C++ Coding Standards" (gist 10191322, superseded by his *C++ Best
Practices*), with two deliberate exceptions noted below. Tools enforce everything that a
tool can check; the rest is review.

- **Language:** C++20, `.hpp` / `.cpp`.
- **Formatting:** stock LLVM style (`.clang-format`): 2-space indent, 80 columns,
  attached braces, no tabs. Additionally `InsertBraces: true` and no single-line
  `if`/loops, so **every block has braces** (gist). Third-party code is excluded
  (`.clang-format-ignore`). Ways to apply it:
  - `cmake --build build --target format` rewrites; `--target check-format` fails on any
    difference (for CI).
  - `scripts/git-hooks/pre-commit` (enable with `git config core.hooksPath scripts/git-hooks`)
    runs `git clang-format --staged --diff` and rejects the commit if the staged lines
    aren't clean. It never modifies files, so unstaged work is safe. To fix, run
    `git clang-format`, review, `git add -u`, and commit again.
  - `.editorconfig` gives editors the same indent/charset/newline rules for every file type.
  - `const` goes on the left (`const T x`). clang-format's `QualifierAlignment` is left
    off, because LLVM warns it can make wrong edits without full semantic information.
- **Naming** (enforced by clang-tidy `readability-identifier-naming`):
  - types, enumerators, template parameters `PascalCase`;
  - functions, methods, variables, parameters `snake_case`;
  - **private and protected data members `m_snake_case`** (gist); public struct fields plain;
  - constants `kPascalCase`; macros `UPPER_CASE`; namespaces lower case.
  - *Exceptions to the gist, chosen 2026-12-11:* parameters get no `t_` prefix (the gist
    author's personal style), and constants are not ALL_CAPS (the C++ Core Guidelines,
    NL.9/ES.9, reserve ALL_CAPS for macros).
- **Headers:** distinctly named include guards `CSI2SIM_<PATH>_HPP` (gist); `""` for
  project headers, `<>` for standard, system and third-party headers; no `using`
  directive or namespace-scope using-declaration in a header (type aliases are fine);
  forward-declare instead of including where only a reference or pointer is needed.
- **Comments:** `//` and `///` only; no `/* */` blocks. Inline argument comments
  (`/*active_low=*/true`) are allowed and checked by `bugprone-argument-comment`.
- **Everything in a namespace:** `csi2sim`, `csi2sim::csi2`, `::phy`, `::video`, `::io`,
  `::sim`, `::viewer`, `::detail`; file-local helpers in an anonymous namespace.
- **Compiler warnings** (`cmake/CompilerWarnings.cmake`, all first-party targets):
  `-Wall -Wextra -Wshadow -Wnon-virtual-dtor -Wpedantic` (the gist's set).
  `CSI2SIM_WARNINGS_AS_ERRORS` adds `-Werror` (ON for top-level builds, OFF as a
  subproject). A warning judged wrong is silenced as locally as possible, with a comment.
- **Static analysis:** `.clang-tidy` (bugprone, performance, modernize, readability subsets,
  `misc-const-correctness`, clang static analyzer; every finding is an error).
  `-DCSI2SIM_ENABLE_CLANG_TIDY=ON` runs it during the build, and `run-clang-tidy -p build`
  runs it on demand. `-DCSI2SIM_ENABLE_CPPCHECK=ON` runs cppcheck if it's installed.
  - Disabled on purpose, with the reason in `.clang-tidy`: `modernize-avoid-c-arrays`,
    `modernize-use-designated-initializers`, `modernize-use-trailing-return-type`,
    `modernize-use-nodiscard`, `bugprone-easily-swappable-parameters`.
  - A suppression is a `NOLINTNEXTLINE(<check>)` on the line, with a comment giving the
    reason. As of 2026-12-11 there are three, all in tests: `std::system` probing for
    ffmpeg (twice), and a deliberately out-of-range `DataType`.
- **Coverage:** `-DCSI2SIM_ENABLE_COVERAGE=ON` (Clang source-based or gcov); every feature
  or fix comes with a test.
- **Safety and performance** (gist part 2):
  - RAII for every resource, including C handles: `std::FILE` in `detail::FilePtr`, SDL
    objects in `SdlPtr`, and the SDL/ImGui sessions as scoped objects. Classes holding
    them follow the rule of zero. No raw `new`/`delete`; `nullptr`, never `NULL`/`0`.
  - No mutable global or function-static state.
  - `const` wherever possible (locals, methods, `const&` parameters); declare variables
    at first use; pre-increment unless the old value is used.
  - Members initialised by default member initialisers or the constructor's initialiser
    list, never assigned in the body; single-argument constructors `explicit`.
  - Prefer the stack; heap only for ownership that needs it.
- **Errors:**
  - Setup, config and I/O failures throw `csi2sim::Error` (a `std::runtime_error`).
  - **Hot paths (per-cycle, per-beat, per-packet decode) never throw or allocate.** They
    record problems in a `Stats` struct the test inspects.
  - Destructors never throw. A sink's destructor closes it implicitly; `FfmpegSink`
    reports a failure there on stderr, and calling `close()` explicitly gets the
    exception instead.
- **Ownership:**
  - Components hold non-owning references to sources, ports and other components; the
    test function owns everything on its stack.
  - `Sim` owns the context, the DUT and the trace.
- **Integer widths:** `uint8_t` for bytes and 1-bit flags at boundaries, `uint32_t`
  for counts and dimensions, `uint64_t` for cycles and beat data. Size and offset
  arithmetic widens before it multiplies (`p + 3 * size_t{x}`), not after.

## 5. Core types

### 5.1 Pixels and frames (`frame.hpp`)

```cpp
enum class PixelFormat : uint8_t { Raw8, Raw10, Raw12, Rgb888, Yuv422_8 };

struct FrameFormat {
    uint32_t width = 0, height = 0;
    PixelFormat format = PixelFormat::Yuv422_8;
    size_t frame_bytes() const;        // storage size, see table
    void validate() const;             // throws on width constraints (below)
};

class Frame {
  public:
    Frame() = default;
    explicit Frame(const FrameFormat&);         // zero-filled
    const FrameFormat& format() const;
    std::span<uint8_t> bytes();  std::span<const uint8_t> bytes() const;
    std::span<const uint8_t> row(uint32_t y) const;
    uint32_t pixel(uint32_t x, uint32_t y) const;    // AXIS-packed value, see 5.2
    void set_pixel(uint32_t x, uint32_t y, uint32_t v);
    void read_row(uint32_t y, uint32_t* px) const;   // whole row of pixel() values (amendment 9)
    void write_row(uint32_t y, const uint32_t* px);  // whole row of set_pixel()
};

struct FrameDiff { uint64_t mismatches; uint32_t first_x, first_y; uint32_t expected, actual; };
FrameDiff compare_frames(const Frame& expected, const Frame& actual);  // throws if formats differ
```

**Storage layout**: chosen to equal an ffmpeg `rawvideo` pixel format, so frames come out
of the ffmpeg pipe straight into `Frame::bytes()` with no conversion.

| PixelFormat | ffmpeg pix_fmt | bytes/px | stored as | width constraint |
|---|---|---|---|---|
| Raw8 | `gray` | 1 | value | — |
| Raw10 | `gray10le` | 2 | little-endian u16, value in bits 9:0 | multiple of 4 |
| Raw12 | `gray12le` | 2 | little-endian u16, value in bits 11:0 | multiple of 2 |
| Rgb888 | `rgb24` | 3 | R, G, B | — |
| Yuv422_8 | `uyvy422` | 2 | U0 Y0 V0 Y1 … | multiple of 2 |

### 5.2 AXI4-Stream pixel packing

`Frame::pixel()` returns the per-pixel value that goes on `tdata`. It follows AMD UG934:

| PixelFormat | bits | pixel value |
|---|---|---|
| Raw8/10/12 | 8/10/12 | sample |
| Rgb888 | 24 | `{R[23:16], B[15:8], G[7:0]}` |
| Yuv422_8 | 16 | `{C[15:8], Y[7:0]}`, C = Cb (U) on even x, Cr (V) on odd x |

Each pixel occupies `pixel_bits` in `tdata` (default: bits rounded up to a multiple of 8).
With `ppc` pixels per clock, pixel *k* of the beat sits at bits `[k*pixel_bits +: pixel_bits]`.
**v1 limit:** `ppc * pixel_bits <= 64`.

### 5.3 Frame I/O (`io/frame_io.hpp`)

```cpp
class FrameSource {                     // pull model
  public:
    virtual ~FrameSource() = default;
    virtual const FrameFormat& format() const = 0;
    virtual bool next(Frame& out) = 0;  // false = exhausted; reuses out's buffer
};
class FrameSink {
  public:
    virtual ~FrameSink() = default;
    virtual void write(const Frame&) = 0;
    virtual void close() {}             // flush, wait for subprocess; also called by dtor
};

enum class Pattern { ColorBars, Ramp, Checker, Random };
class PatternSource  : public FrameSource { PatternSource(FrameFormat, Pattern, uint32_t frames, uint64_t seed = 1); };
class RawFileSource  : public FrameSource { RawFileSource(path, FrameFormat, uint32_t max_frames = 0); };
class FfmpegSource   : public FrameSource { FfmpegSource(path, FrameFormat, FfmpegSourceOptions = {}); };
class MemorySource   : public FrameSource { explicit MemorySource(std::vector<Frame>); };
class RawFileSink    : public FrameSink  { RawFileSink(path); };
class FfmpegSink     : public FrameSink  { FfmpegSink(path, FrameFormat, double fps = 30); };
class MemorySink     : public FrameSink  { std::vector<Frame> frames; };

struct VideoInfo { uint32_t width, height; double fps; };
VideoInfo probe_video(const std::string& path);   // ffprobe
```

- **`FfmpegSource`** runs, via `posix_spawnp` with no shell and a pipe:
  `ffmpeg -nostdin -loglevel error [-ss start] -i <path> -vf scale=W:H:flags=area -pix_fmt <fmt> [-frames:v N] -f rawvideo pipe:1`
  It reads exactly `frame_bytes()` per `next()`. If W or H is 0, the source's size comes
  from `probe_video`. ffmpeg decodes in parallel in its own process, so the pipe is the
  prefetch buffer.
- **`FfmpegSink`** pipes rawvideo into ffmpeg. For `.mp4/.mkv/.mov` outputs it adds
  `-c:v libx264 -pix_fmt yuv420p`. A path containing `%` (e.g. `out_%04d.png`) writes an
  image sequence.
- **Helper:** `detail::Subprocess` (private) does spawn, pipe fd, `read_exact`/`write_all`
  and `wait`, and reports a non-zero exit as an `Error`. SIGPIPE is suppressed per-fd
  with `F_SETNOSIGPIPE` where available (macOS); elsewhere SIGPIPE is ignored
  process-wide while a sink is open.

## 6. CSI-2 protocol (`csi2/`)

### 6.1 Packets (`packet.hpp`)

```cpp
enum class DataType : uint8_t {
    FrameStart = 0x00, FrameEnd = 0x01, LineStart = 0x02, LineEnd = 0x03,
    Yuv422_8 = 0x1E, Rgb888 = 0x24, Raw8 = 0x2A, Raw10 = 0x2B, Raw12 = 0x2C,
};
constexpr bool is_short(DataType dt);           // dt <= 0x0F
DataType data_type_for(PixelFormat);

struct PacketHeader { uint8_t vc = 0; DataType dt; uint16_t wc = 0; };

uint8_t  ecc(uint32_t d24);                     // 6-bit parity, bits 7:6 = 0 (CSI-2 v1.3)
uint16_t crc16(std::span<const uint8_t>);       // see below
void     write_header(const PacketHeader&, uint8_t out[4]);

enum class EccResult : uint8_t { Ok, Corrected, Uncorrectable };
struct HeaderDecode { PacketHeader header; EccResult ecc; };
HeaderDecode read_header(const uint8_t in[4]);  // applies single-bit correction
```

- **Wire header:** `DI = {VC[1:0], DT[5:0]}`, `WC[7:0]`, `WC[15:8]`, `ECC`.
- **ECC:** computed over `D[23:0] = {WC, DI}` (D0 = DI bit 0) with the CSI-2 Hamming
  parity matrix. The 24 data-bit syndromes are distinct and are not powers of two, so a
  single-bit error is located and corrected.
- **CRC:** CRC-16, polynomial x¹⁶+x¹²+x⁵+1, processed LSB first (reflected form 0x8408),
  seed 0xFFFF, no final XOR. It's sent LSB byte first.
- **Short packets:** FS/FE carry the frame number in WC (1..65535, wraps past 0;
  0 = disabled). LS/LE carry the line number (1-based).

### 6.2 Payload (`payload.hpp`)

```cpp
size_t payload_size(PixelFormat, uint32_t width);                 // = WC
void pack_line(const Frame&, uint32_t y, std::span<uint8_t> out);  // out.size() == payload_size
void unpack_line(std::span<const uint8_t> in, Frame&, uint32_t y);
```

| Format | WC | byte order on the wire |
|---|---|---|
| Raw8 | W | P0, P1, … |
| Raw10 | 5W/4 | P0[9:2] P1[9:2] P2[9:2] P3[9:2] {P3[1:0],P2[1:0],P1[1:0],P0[1:0]} |
| Raw12 | 3W/2 | P0[11:4] P1[11:4] {P1[3:0],P0[3:0]} |
| Rgb888 | 3W | B, G, R per pixel |
| Yuv422_8 | 2W | U0 Y0 V0 Y1 … (identical to storage) |

### 6.3 Encoder (`encoder.hpp`)

```cpp
struct EncoderConfig {
    uint8_t vc = 0;
    bool line_sync_packets = false;   // emit LS/LE around each line
    bool frame_numbers = true;        // FS/FE WC = frame counter, else 0
};

enum class FaultKind : uint8_t {
    FlipHeaderBit,      // param = bit 0..29 (0..23 data, 24..29 ECC) → corrected (amendment 2)
    FlipHeaderTwoBits,  // flips param, param+1                     → uncorrectable
    FlipPayloadByte,    // param = byte index → CRC error
    TruncatePayload,    // param = bytes removed → WC mismatch / CRC error
    DropPacket,
};
enum class PacketSelect : uint8_t { FrameStart, FrameEnd, Line };
struct Fault { uint32_t frame; PacketSelect packet; uint32_t line = 0; FaultKind kind; uint32_t param = 0; };

struct PacketSpan { uint32_t offset, size; };
struct EncodedFrame {                 // one frame's packets, contiguous
    std::vector<uint8_t> bytes;
    std::vector<PacketSpan> packets;  // each packet = one HS burst at the PPI level
};

class Encoder {
  public:
    explicit Encoder(EncoderConfig = {}, std::vector<Fault> faults = {});
    void encode(const Frame&, EncodedFrame& out);  // reuses out's capacity; advances frame counter
    uint32_t frames_encoded() const;
};
```

Faults are a fixed schedule, not probabilities, so a test states exactly which error it
expects to see. The encoder applies them after encoding the targeted packet.

### 6.4 Decoder (`decoder.hpp`), the reference receiver

```cpp
struct DecoderStats {
    uint64_t packets, frames, lines;
    uint64_t ecc_corrected, ecc_uncorrectable, crc_errors, truncated_packets;
    uint64_t word_count_errors;       // amendment 1
    uint64_t unexpected_data_type, line_count_errors, fs_without_fe, fe_without_fs;
    uint64_t frame_number_errors;
    uint64_t errors() const;          // sum of all error counters
};

class Decoder {
  public:
    explicit Decoder(FrameFormat expected, uint8_t vc = 0);
    void push_burst(std::span<const uint8_t> bytes);  // ≥1 packets back to back
    bool pop_frame(Frame& out);                       // completed frames, FIFO
    const DecoderStats& stats() const;
};
```

Behaviour:
- After an uncorrectable header it drops the rest of the burst, because the length is
  unknown.
- A line with a CRC error is still unpacked, and the error is counted.
- A frame completes on FE. If it had the wrong number of lines it's counted as an error
  and still delivered, so a test can look at it.

## 7. PPI model (`phy/ppi.hpp`)

Models the output of a D-PHY RX (the PPI). Per lane and per byte-clock cycle:
`active` (RxActiveHS), `sync` (RxSyncHS), `valid` (RxValidHS) and `data[7:0]` (RxDataHS).

```cpp
struct PpiConfig {
    uint8_t lanes = 2;                    // 1..4
    uint32_t lp_gap_cycles = 16;          // idle between bursts, must be >= 1 (amendment 4)
    uint32_t frame_gap_cycles = 1000;     // extra idle after FE
    std::array<uint8_t, 4> lane_skew{};   // per-lane delay in cycles (deskew testing)
};
struct PpiCycle {                         // lane i in data bits [8i+7:8i] / flag bit i
    uint32_t data = 0;
    uint8_t valid = 0, active = 0, sync = 0;
};

class PpiTransmitter {                    // frames → per-cycle lane values
  public:
    PpiTransmitter(io::FrameSource&, csi2::Encoder&, PpiConfig);
    PpiCycle next();                      // advance one byte-clock cycle
    bool done() const;                    // source exhausted and last burst sent
    uint64_t bursts_sent() const, frames_sent() const;   // amendment 4
};

struct PpiReceiverStats { uint64_t bursts, lane_errors; };   // amendment 4

class PpiReceiver {                       // per-cycle lane values → bursts → Decoder
  public:
    PpiReceiver(csi2::Decoder&, uint8_t lanes);
    void push(const PpiCycle&);
    const PpiReceiverStats& stats() const;
    /// Called with each merged burst just before it is decoded (amendment 15).
    void set_burst_observer(std::function<void(std::span<const uint8_t>)>);
};
```

**Lane timing (v1 convention):**
- Burst byte *k* goes to lane `k % N`, as that lane's byte number `k / N`.
- On lane *i*, with skew `s_i`:
  - `active` is high from one cycle before its first byte to one cycle after its last;
  - `valid` is high while it carries a byte;
  - `sync` is high together with its first byte. The 0xB8 sync byte itself is consumed by
    the PHY and not presented.
- Lanes whose byte count is shorter (packet length not a multiple of N) finish one cycle
  earlier, which is real CSI-2 behaviour.
- The next burst starts `lp_gap_cycles` after every lane is inactive again.
- Each packet is its own burst.

**Hot path:** the transmitter encodes a whole frame into `EncodedFrame` when the previous
one finishes, which is one allocation-free pass over the frame. After that, `next()` only
does index arithmetic. `PpiReceiver` collects each lane's bytes while that lane is
`active`. When all lanes are idle it interleaves the lanes back into a burst (this also
undoes skew) and calls `Decoder::push_burst`. An optional burst observer (amendment 15)
sees each merged burst first; it runs once per burst, never per cycle.

## 8. AXI4-Stream video model (`video/axis_video.hpp`)

```cpp
struct AxisVideoConfig {
    uint8_t ppc = 1;                 // pixels per beat: 1, 2, 4, 8
    uint8_t pixel_bits = 0;          // 0 = bits rounded up to bytes
    uint32_t h_blank = 0;            // idle cycles after each line (tvalid low)
    uint32_t v_blank = 0;            // idle cycles after each frame
    double valid_probability = 1.0;  // source: random tvalid gaps; sink: tready probability
    uint64_t seed = 1;
};
struct AxisBeat { uint64_t data = 0; bool user = false, last = false; };

class BeatGenerator {                // source-side state machine
  public:
    BeatGenerator(io::FrameSource&, AxisVideoConfig);
    bool next(AxisBeat& out);        // next beat to offer; false = idle cycle
    void accept();                   // the offered beat was taken
    bool done() const;
    uint64_t frames_sent() const;    // amendment 3
    bool wants_frame() const;        // next next() would fetch a new frame (amendment 14)
};

struct AssemblerStats {                 // amendment 3
    uint64_t beats, frames;
    uint64_t missing_sof;               // beats dropped while waiting for tuser
    uint64_t truncated_frames;          // tuser before the previous frame finished
    uint64_t early_eol, late_eol, protocol_violations;
    uint64_t errors() const;
};
class FrameAssembler {               // sink-side
  public:
    FrameAssembler(FrameFormat, AxisVideoConfig);
    void push(const AxisBeat&);      // one accepted beat
    bool pop_frame(Frame& out);
    size_t frames_ready() const;
    const AssemblerStats& stats() const;
};
```

- **Beat rules:**
  - `tuser = 1` on the first beat of a frame only; `tlast = 1` on the last beat of each line.
  - Once `tvalid` is high, the beat is held unchanged until it's accepted (AXI rule).
  - Random gaps are only inserted between beats, never by retracting `tvalid`.
- **Assembler recovery** (it behaves like AMD's video IP):
  - Beats before the first `tuser` are dropped (`missing_sof`).
  - A `tuser` in the middle of a frame starts a new frame.
  - A line that ends early or late is counted (`early_eol`/`late_eol`) and the position
    resyncs at `tlast`.
- **Protocol checking:** the sink component also checks the DUT's output (§9).

## 9. Simulation layer (`sim/`)

### 9.1 Scheduler: `Sim<Dut>`

```cpp
struct SimOptions {
    std::string trace_path;          // "" = $CSI2SIM_TRACE if set, else no trace (amendment 8)
    uint64_t seed = 1;               // VerilatedContext::randSeed
    bool randomize_reset = true;     // VerilatedContext::randReset(2) (with --x-initial unique)
};

class Component {
  public:
    virtual ~Component() = default;
    virtual void on_reset() {}       // drive idle values; called when Sim::reset() starts (amendment 7)
    virtual void drive() {}          // set DUT inputs for this cycle
    virtual void sample() {}         // observe signals right before the rising edge
};

template <class Dut>
class Sim {
  public:
    explicit Sim(SimOptions = {});                       // clock = dut.clk | dut.aclk | dut.clock
    template <class ClockFn> Sim(ClockFn pick_clock, SimOptions = {});   // [](Dut& d) -> CData& { ... }
    ~Sim();                                              // dut.final(), close trace
    Dut& dut();
    VerilatedContext& context();
    void add(Component&);
    void step(uint64_t cycles = 1);
    template <class Pred> bool run_until(Pred done, uint64_t max_cycles);   // false on timeout
    void reset(CData& rst, bool active_low, uint32_t cycles = 10);
    uint64_t cycle() const;
};
```

Clock auto-detection uses a C++20 `requires` expression. Verilator ports are reference
members (`CData& aclk`), so they're bound by reference, not by pointer-to-member.

**One cycle:**
```
for c in components: c.drive()          // inputs for this cycle
clk = 0; eval(); dump(t++)              // combinational settle (e.g. tready = f(tvalid))
for c in components: c.sample()         // handshakes as they are at the edge
clk = 1; eval(); dump(t++)              // rising edge: registers update
```
`sample()` sees exactly the values that are present at the rising edge, so `valid && ready`
there means the transfer happens on that edge. Component state changes in `sample()` take
effect on the DUT in the next `drive()`. This is the ordering that avoids the
read-after-write races we hit with cocotb.

Cost per cycle: two `eval()` calls plus one virtual call per component per phase. There
is no tracing unless it's enabled.

**Reset (amendment 7):** `reset()` calls every component's `on_reset()`, then clocks the
DUT for `cycles` with reset asserted. During that time it does **not** call
`drive()`/`sample()`. Otherwise a source would present beats during reset, and a DUT
whose `tready` is high in reset would silently swallow them.

### 9.2 Port binding (`sim/ports.hpp`)

```cpp
template <class TData> struct AxisPorts { TData& tdata; CData& tvalid; CData& tready; CData& tuser; CData& tlast; };
template <class TData> struct PpiPorts  { TData& data;  CData& valid;  CData& active; CData& sync; };
template <class TData> AxisPorts<TData> axis_ports(TData&, CData&, CData&, CData&, CData&);
template <class TData> PpiPorts<TData>  ppi_ports(TData&, CData&, CData&, CData&);
```

`TData` is whichever integral type Verilator chose for the port (CData, SData, IData or
QData). The direction depends on the role: on a source `tready` is read; on a sink it's
driven.

### 9.3 Components

| Component | Wraps | drive() | sample() |
|---|---|---|---|
| `AxisVideoSource<T>` | BeatGenerator | presents held beat or idle; idle at a frame boundary while `hold_frames(true)` (amendment 14) | if `tvalid && tready`: `accept()` |
| `AxisVideoSink<T>` | FrameAssembler | sets `tready` (random with seeded RNG) | if handshake: `push(beat)`; protocol check |
| `PpiSource<T>` | PpiTransmitter | writes `next()` cycle to ports | — |
| `PpiSink<T>` | PpiReceiver | — | reads ports, `push()` |

**Sink protocol checks** (counted in `protocol_violations`):
- `tvalid` must not drop while it's stalled (high with `tready` low).
- `tdata`, `tuser` and `tlast` must not change while it's stalled.

## 10. Build integration

```cmake
# consumer project
add_subdirectory(path/to/csi2sim csi2sim)     # or FetchContent
csi2sim_add_testbench(tb_axis_invert
    TOP axis_video_invert
    RTL rtl/axis_video_invert.sv
    SOURCES tb/tb_axis_invert.cpp
    [PARAMS DATA_W=16]            # → -GDATA_W=16
    [INCLUDE_DIRS ...]            # → -I, and their *.sv/*.svh/*.v/*.vh become dependencies
    [DEPENDS ...]                 # extra files that trigger re-Verilation
    [VERILATOR_ARGS ...]
    [TRACE]                       # build with --trace-fst
    [STANDALONE])                 # sources have their own main(): no doctest, no CTest (amendment 16)
```

The helper creates an executable that links `csi2sim::sim` (and through it
`csi2sim::core`) and doctest's main, applies the project warnings and analysis settings
(§4), and registers it with CTest. With `STANDALONE` it skips doctest and CTest, which is
how GUI viewers are built.

**How the model is built (amendment 6).** A custom command runs, at build time:
```
verilator --cc --build -j 0 --top-module <TOP> --prefix V<TOP> -Mdir <bin>/<name>.verilator \
          -O3 --x-assign fast --x-initial unique -Wno-fatal  [-G..] [-I..] [--trace-fst] \
          -MAKEFLAGS "CXX=<cmake c++> OPT_FAST=-O2 OPT_SLOW=-O1 OPT_GLOBAL=-O2"  <RTL>
```
This uses Verilator's own makefiles to produce `libV<TOP>.a` and `libverilated.a`, which
the testbench links. The command depends on the RTL, include-dir and `DEPENDS` files.

Other details:
- `TRACE` adds `VM_TRACE=1 VM_TRACE_FST=1` and links `-lz`.
- On macOS the link uses `-U` for the optional `sc_time_stamp`/`vl_time_stamp64`
  callbacks, the same way `verilated.mk` does.
- We deliberately don't use Verilator's CMake `verilate()`; see amendment 6.

**Runtime environment variables:**
- `CSI2SIM_TRACE=<path.fst>`: read by `Sim` itself, so it works for every testbench
  (amendment 8). Every `Sim` in the process writes to that path, so select one test with
  doctest's `-tc=`.
- `CSI2SIM_VIDEO=<path>`, `CSI2SIM_OUT=<path>`: read by the `axis_invert` example. They're
  a convention for your own testbenches.

**Targets** (amendment 17). Consumers link the aliases:

| Alias | Kind | Contents |
|---|---|---|
| `csi2sim::core` | static | `libs/core` |
| `csi2sim::sim` | interface | `libs/sim` headers; links `csi2sim::core` |
| `csi2sim::viewer_model` | static | `libs/viewer` model half; links `csi2sim::core` |
| `csi2sim::viewer` | static | the SDL3 window; links `viewer_model`, `sim`, ImGui (viewer builds only) |
| `csi2sim::doctest`, `csi2sim::doctest_main` | interface, static | vendored doctest |

**Top-level CMake options:**

| Option | Default |
|---|---|
| `CSI2SIM_BUILD_TESTS` | ON |
| `CSI2SIM_BUILD_EXAMPLES` | ON |
| `CSI2SIM_BUILD_CLI` (was `CSI2SIM_BUILD_TOOLS`, amendment 17) | ON |
| `CSI2SIM_BUILD_VIEWER` (amendment 13; needs SDL3) | ON |
| `CSI2SIM_WARNINGS_AS_ERRORS` (amendment 18) | ON |
| `CSI2SIM_EXAMPLES_TRACE` (amendment 11) | OFF |
| `CSI2SIM_ENABLE_CLANG_TIDY` (amendment 18) | OFF |
| `CSI2SIM_ENABLE_CPPCHECK` (amendment 18) | OFF |
| `CSI2SIM_ENABLE_COVERAGE` (amendment 18; use a Debug build) | OFF |

When csi2sim is used as a subproject, every option that defaults to ON defaults to OFF
instead. Top-level builds put all executables in `build/bin/`, and add the `format` and
`check-format` targets. `ppi_loopback` is built three times (`tb_ppi_loopback_l{1,2,4}`),
because `LANES` is an RTL parameter.

**CMake modules** (`cmake/`, amendment 18): `Csi2simTestbench` (`csi2sim_add_testbench`),
`CompilerWarnings` (`csi2sim_set_warnings`), `StaticAnalysis`
(`csi2sim_enable_static_analysis`), `Coverage` (`csi2sim_enable_coverage`) and `Format`.
Every first-party target calls `csi2sim_configure_target()`, which applies the three.

On macOS with Homebrew's clang-tidy, `StaticAnalysis` passes `-isysroot <SDK>` and
`-stdlib++-isystem <SDK>/usr/include/c++/v1`. Without them clang-tidy pairs LLVM's own
libc++ headers with the SDK's C headers when CMake drives it, and `<float.h>` loses
`FLT_MIN`.

## 11. CLI (`apps/cli/main.cpp`)

```
csi2sim encode -i <video|raw> -o out.csi2 --format <fmt> [--size WxH] [--frames N]
               [--raw] [--line-sync] [--vc N] [--hex --lanes N]
csi2sim decode -i in.csi2 -o <out|-> --format <fmt> --size WxH [--vc N]
csi2sim probe  -i in.mp4
```

- **`.csi2` file:** raw concatenated packets. They're self-delimiting through the header
  WC. `decode` feeds the whole file to the decoder as one burst. After an uncorrectable
  header the rest of the file is lost, which is the same behaviour as within a burst.
- **`--raw`** (amendment 10): the input is a headerless raw-frame file, and `--size` is
  required.
- **`--hex`:** writes one line per PPI cycle in `$readmemh` format, so non-Verilator
  simulators (Icarus) can replay a stream. The word is
  `{sync[N], active[N], valid[N], data[8N]}`, MSB to LSB. It uses `lp_gap_cycles = 4` and
  `frame_gap_cycles = 64`.
- **`decode -o`:** `.raw`/`.yuv`/`.bin` write raw frames, `-` writes nothing, and anything
  else goes through ffmpeg.
- **`decode`:** prints `DecoderStats`. It exits 1 on any decode error and 2 on usage or I/O
  errors.

## 12. Testing strategy

1. **Unit tests** (no Verilator): `csi2sim_core_tests` (`libs/core/tests`) and
   `csi2sim_viewer_tests` (`libs/viewer/tests`, no SDL; §15.8):
   - ECC: syndrome uniqueness, and every single-bit error is corrected.
   - CRC: spec example vectors.
   - Payload: pack/unpack round-trip for every format, plus a hand-computed RAW10 vector.
   - Encoder → Decoder round-trip, with every fault kind producing exactly the expected
     counter.
   - PPI: transmitter → receiver round-trip for 1–4 lanes, with and without skew.
   - AXIS: BeatGenerator → FrameAssembler with random stalls on both sides.
   - Frame I/O: Pattern and RawFile; Ffmpeg is tested if `ffmpeg` is on PATH (an MP4 is
     generated with `testsrc`).
2. **Examples as integration tests**, through Verilator:
   - `axis_invert`: pattern and real video, random stalls, golden compare.
   - `ppi_loopback`: lanes through registered RTL, decoded back to identical frames.
3. **CLI round-trip:** `apps/cli/cli_roundtrip.sh` (CTest `csi2sim_cli_roundtrip`, needs
   ffmpeg).
4. **Mutation sanity:** break each example's RTL by hand once and confirm the test fails.
5. **Benchmark:** `axis_invert` prints cycles/s and the testbench overhead. The overhead
   is measured by running the components against plain variables with no DUT.
6. **Static checks** (amendment 18): the build is warning-free with `-Werror`;
   `check-format` and clang-tidy (`.clang-tidy`) report nothing. Coverage is measured with
   `CSI2SIM_ENABLE_COVERAGE` (2026-12-11: 86% of lines in `libs/` and `apps/`).

### Performance targets (revised by amendment 9)

| What | Original target | Measured, M1, quiet machine | Status |
|---|---|---|---|
| Testbench overhead (1 source + 1 sink) | < 10 ns/cycle | 13.4 ns/cycle | missed; accepted (amendment 9) |
| `axis_invert` throughput, no trace | ≥ 5 M cycles/s | ~10.7 M cycles/s (~195 ms per 1080p frame) | met |

The figures are best-of-N runs, with a calibration loop checked to confirm the CPU wasn't
contended. Under background load the same binary measured 5–9 M cycles/s.

**Mutation sanity (done 2026-11-17).** Eight hand mutations were applied to the example
RTL, and all eight were caught:
- axis_invert:
  - ignore backpressure
  - drop `tuser`
  - invert ignores enable
  - `tlast` stuck low
  - valid ignores ready
- ppi_loopback:
  - drop sync
  - corrupt a data bit
  - swap lanes

## 13. Implementation plan

| # | Milestone | Done when |
|---|---|---|
| M0 | Scaffold: CMake, clang-format, doctest, this doc | empty lib + test target build |
| M1 | frame + csi2 packet/payload/encoder/decoder | unit tests 1 pass |
| M2 | io: Pattern, RawFile, Memory, Ffmpeg source/sink, probe | I/O tests pass incl. ffmpeg |
| M3 | video/ + phy/ pure models | AXIS + PPI unit round-trips pass |
| M4 | sim/ layer + `axis_invert` example + benchmark | example passes, perf measured |
| M5 | `ppi_loopback` example | passes for 1, 2, 4 lanes |
| M6 | CLI | encode → decode round-trip clean |
| M7 | README, final format pass, doc amendments reconciled | — |
| M8 | Viewer (§15, amendment 13): core view model + tests, `hold_frames`/observer hooks, `VideoPipeline`, SDL3/ImGui window, `view_axis_invert` | unit tests + `--headless` CTest pass; screenshot checked; real clip runs live |
| M9 | Cleanup (amendments 17–18): per-library layout, clang-format/clang-tidy/hook tooling, gist conventions | clean `-Werror` build; `check-format`, clang-tidy and every CTest pass; viewer screenshot re-checked |

## 14. Risks and open questions

- **CRC/ECC correctness depends on the spec tables.** This is mitigated by the spec CRC
  vectors and by the Hamming-property tests. If a spec vector fails, that is resolved
  before moving on.
- **AXIS packing vs AMD CSI-2 RX Subsystem.** Its output ordering per data type may not
  match UG934 exactly. Packing is isolated in `Frame::pixel()`, so it's a one-place
  change. It needs checking against PG232 before hardware bring-up.
- **Single clock domain.** A real receiver crosses from the byte clock to the video
  clock. Multi-clock `Sim` is future work.
- **`tdata` ≤ 64 bits.** `VlWide` ports (for example 4ppc RGB, 96 bits) need an
  overload in `ports.hpp`. That's deferred until someone needs it.

## 15. Viewer (added by amendment 13)

A desktop GUI that runs one simulation live and shows every stage of the camera path:
the frame the camera produces, the CSI-2 link carrying it, the AXI4-Stream video going
into your RTL, and what comes out, checked against a golden model.

### 15.1 Pipeline being shown

```
 camera model (C++)                CSI-2 RX model (C++)                     Verilator
 ┌──────────────────────┐  lanes  ┌─────────────────────────┐  AXIS in  ┌───────────┐  AXIS out  ┌──────────────┐
 │ FrameSource (ffmpeg/ │ ──────► │ PpiReceiver ─► Decoder  │ ────────► │ your RTL  │ ─────────► │ AxisVideoSink│ ─► golden check
 │ pattern) ─► Encoder  │  PPI    │ ─► frame queue (≤ N)    │ AxisVideo │ (DUT)     │            │  (+ ffmpeg   │    (+ optional
 │ ─► PpiTransmitter    │         │  stands in for AMD's    │ Source    └───────────┘            │   file out)  │     .mp4 out)
 └──────────────────────┘         │  MIPI CSI-2 RX IP       │
                                  └─────────────────────────┘
```

- **Why the CSI-2 receiver is C++, not RTL.** On the KV260 the CSI-2 receiver is AMD's
  MIPI CSI-2 RX Subsystem, and user logic sees AXI4-Stream video. The viewer models
  that: the link is shown at PPI level, decoded by the reference `Decoder`, and only the
  AXIS side goes through Verilator. The GUI labels the RX stage as a model.
- **One clock.** One simulated cycle is one PPI byte-clock cycle *and* one AXIS clock
  (the v1 single-clock rule, §1). With 2 lanes and YUV422 the link carries one pixel per
  cycle, slightly less than the AXIS side after header and LP-gap overhead, so the DUT
  waits for frames. With more lanes the link is faster.
- **Frame-level handover.** The RX model hands *whole* frames to the AXIS source, so there
  is one frame of latency between link and DUT. The real IP streams line by line. A
  bounded queue (`rx_queue_frames`, default 2) sits between them; when it is full the
  oldest decoded frame is dropped and counted, as a real receiver would overflow.
- The AXIS source holds off at frame boundaries while the queue is empty
  (`AxisVideoSource::hold_frames`, amendment 14), so "no frame yet" never looks like end
  of stream.

### 15.2 Layering

All under `libs/viewer/include/csi2sim/viewer/`, namespace `csi2sim::viewer`
(amendment 17):
```
 viewer.hpp                    csi2sim::viewer        SDL3 + Dear ImGui window; worker thread runs a Pipeline
 video_pipeline.hpp            header-only            VideoPipeline<Traits>: the §15.1 chain around one DUT
                                                      (needs csi2sim::sim and verilated.h)
 board.hpp, pipeline.hpp,      csi2sim::viewer_model  Board (thread-safe snapshot exchange), Pipeline interface,
 image.hpp                                            PipelineConfig, RepeatSource, inspect_packet(),
                                                      run_headless(), LivePainter, to_rgba()
```

The window knows nothing about Verilator: it talks to an abstract `Pipeline`. The
Verilator-facing glue is header-only, like `csi2sim::sim`. The model is its own library,
so it's unit-tested without SDL or Verilator.

### 15.3 API

```cpp
namespace csi2sim::viewer {

struct AxisSample { uint64_t data = 0; uint8_t valid = 0, ready = 0, user = 0, last = 0; };
struct CycleSample { uint64_t cycle = 0; phy::PpiCycle lanes; AxisSample in, out; };

struct PacketInfo {                       // one burst seen by the RX
    uint64_t cycle = 0;                   // cycle the burst ended
    csi2::PacketHeader header;
    csi2::EccResult ecc = csi2::EccResult::Ok;
    bool long_packet = false, crc_ok = true, truncated = false;
    uint32_t bytes = 0;
};
PacketInfo inspect_packet(std::span<const uint8_t> burst, uint64_t cycle);

struct Image {                            // one picture panel
    Frame frame;
    uint64_t index = 0;                   // frame number shown
    uint32_t line = 0;                    // next line being painted (live panels)
    uint64_t version = 0;                 // bumps when pixels change; GUI re-uploads on change
};

struct Snapshot {                         // everything the GUI draws; copied out under a lock
    uint64_t cycle = 0, version = 0;
    double cycles_per_second = 0;
    bool done = false;
    std::string title, error;
    Image source, dut_in, dut_out;
    std::vector<CycleSample> wave;        // oldest .. newest
    std::vector<PacketInfo> packets;      // oldest .. newest
    uint8_t lanes = 0;
    uint32_t pixel_bits = 0;
    LinkStats link;                       // frames/bursts sent, rx queue depth, dropped frames
    phy::PpiReceiverStats rx;
    csi2::DecoderStats decoder;
    AxisStats axis;                       // beats in/out, stall cycles in/out
    video::AssemblerStats assembler;
    GoldenStats golden;                   // enabled, checked, mismatched, last FrameDiff
    std::vector<Knob> knobs;              // current DUT knob values
};

struct Knob { std::string name; int value = 0, min = 0, max = 1; };   // max == 1 → checkbox

struct Controls {
    bool running = true;
    uint32_t step_frames = 0;             // pending "run to next output frame" requests
    uint64_t step_cycles = 0;             // pending single-cycle steps
    double cycles_per_second = 0;         // 0 = as fast as possible
    bool restart = false, quit = false;
    std::vector<int> knobs;               // requested knob values
    uint64_t generation = 0;              // bumped on every change
};

class Board {                             // the only shared object between the two threads
  public:
    void publish(const std::function<void(Snapshot&)>& fill);   // sim thread
    bool read_if_newer(Snapshot& out);                          // GUI thread; false = unchanged
    Controls controls() const;                                  // sim thread
    void update_controls(const std::function<void(Controls&)>&);// GUI thread
};

class Pipeline {
  public:
    virtual ~Pipeline() = default;
    /// Run up to `max_cycles`; stop early when an output frame completes if `stop_on_frame`.
    virtual uint64_t run(uint64_t max_cycles, bool stop_on_frame) = 0;
    virtual bool done() const = 0;
    virtual uint64_t output_frames() const = 0;
    virtual void set_knobs(std::span<const int>) = 0;  // applied at the next input frame start
    virtual void publish(Snapshot&) = 0;               // copy current state (lock held by Board)
};

/// Loops a source by re-opening it (ffmpeg sources cannot rewind).
class RepeatSource : public io::FrameSource { ... };

/// Paints accepted AXIS beats into a frame as they arrive: the "scan-in" panels.
class LivePainter { public: LivePainter(FrameFormat, video::AxisVideoConfig);
                    void push(const video::AxisBeat&); ... };

/// Frame → 8-bit RGBA for display. Gray for RAW (top 8 bits), BT.601 limited range for YUV422.
void to_rgba(const Frame&, std::vector<uint8_t>& rgba);
}
```

```cpp
// csi2sim/viewer/video_pipeline.hpp (Verilator side)
template <class Traits> class VideoPipeline : public Pipeline {
    explicit VideoPipeline(const PipelineConfig&); ...
};

// csi2sim/viewer/pipeline.hpp (viewer_model: pure data, so the window can fill it from
// the command line for any DUT)
struct PipelineConfig {
    std::function<std::unique_ptr<io::FrameSource>()> open_source;  // re-called to loop
    bool loop = true;
    phy::PpiConfig link{.lanes = 2, .lp_gap_cycles = 16, .frame_gap_cycles = 1000};
    csi2::EncoderConfig encoder{.line_sync_packets = true};
    video::AxisVideoConfig axis_in, axis_out;
    uint32_t rx_queue_frames = 2;
    uint32_t wave_cycles = 2048, packet_history = 64;
    std::string output_path;              // optional: DUT output written with FfmpegSink
};
HeadlessResult run_headless(Pipeline&, uint64_t frames, uint64_t max_cycles);

// csi2sim/viewer/viewer.hpp (csi2sim::viewer)
int run(PipelineFactory, const ViewerOptions&);
int run_cli(int argc, char** argv,
            std::function<std::unique_ptr<Pipeline>(const PipelineConfig&)> make,
            const std::string& title);   // a whole viewer main(): parse §15.6, run

// What a user writes per DUT (the "Traits" concept):
struct InvertTraits {
    using Dut = Vaxis_video_invert;
    static constexpr const char* kName = "axis_video_invert";
    static auto input(Dut& d)  { return sim::axis_ports(d.s_axis_tdata, ...); }
    static auto output(Dut& d) { return sim::axis_ports(d.m_axis_tdata, ...); }
    static void reset(sim::Sim<Dut>& s) { s.reset(s.dut().aresetn, true); }
    static std::vector<viewer::Knob> knobs() { return {{"invert_en", 1, 0, 1}}; }  // optional
    static void apply(Dut& d, std::span<const int> k) { d.invert_en = k[0]; }      // optional
    static void reference(const Frame& in, std::span<const int> k, Frame& out);    // optional golden
};
```

`knobs`, `apply` and `reference` are detected with `requires`; without `reference` the
golden panel says "no reference model".

**Knobs change only at input frame boundaries** (when the AXIS source starts a frame),
and each input frame remembers the knob values it was sent with, so the golden model
uses the right settings. A DUT that reads a knob deep in its pipeline could still mix
settings within one output frame; that is shown as a golden mismatch, not hidden.

### 15.4 Threads and cost

- macOS requires the window on the main thread, so the **GUI runs on the main thread**
  and the **simulation on one worker thread**. The Verilator model is created, used and
  destroyed only on the worker (restart = destroy + recreate there).
- The worker runs in **chunks** (≤ 20 000 cycles, a few ms) and between chunks reads
  `Controls` and publishes a snapshot at most every 16 ms. Nothing per cycle takes a lock.
- Per cycle the pipeline adds: one PPI transmit + receive step, one `CycleSample` written
  to a ring (plain struct copy), and `LivePainter::push` on handshakes. Per burst:
  `inspect_packet` (header + CRC). Target: the viewer at full speed within 2× of the bare
  `axis_invert` benchmark. Measured: 7.6–11 M cycles/s (2–4 lanes, with and without
  backpressure) against ~10.7 M for the bare benchmark: met.
- Images are copied into the snapshot only when their `version` changed, and the GUI
  converts/uploads a texture only when the version it shows is stale.
- Speed control: `cycles_per_second` (0 = unlimited) is enforced by the worker with a
  running budget, so slow speeds show lines scanning in and waveforms crawling.

### 15.5 Window

```
┌ ▶/⏸  ⏭ frame  ⏩ N cycles  speed [log slider | max]  ⟲ restart │ knobs: [x] invert_en │ cycle · Mcyc/s · status
├────────────────────┬────────────────────┬────────────────────┐
│ 1 Camera source    │ 2 Into your RTL    │ 3 RTL output       │  images keep aspect; live panels draw a
│  frame #           │  frame #, line y   │  golden ✓ / ✗      │  marker at the line being painted
├────────────────────┴──────────┬─────────┴────────────────────┤
│ CSI-2 link: per-lane waveform │ packet log: cycle VC type WC ECC CRC
├───────────────────────────────┴──────────────────────────────┤
│ AXI4-Stream: s_axis / m_axis tvalid tready tuser tlast tdata  │ stats: link, RX, AXIS, golden
└──────────────────────────────────────────────────────────────┘
```

- Waveforms share one time axis: the last *W* cycles (zoom slider 16..2048), newest at
  the right. Buses show hex values when there is room; hovering shows the cycle and values.
- Every panel header has a tooltip saying what that stage is in real hardware.

### 15.6 Command line (per viewer executable)

```
view_axis_invert [video] [--size WxH] [--format yuv422|raw8|raw10|raw12] [--lanes 1-4]
                 [--frames N] [--no-loop] [--out out.mp4] [--speed CYC_PER_S]
                 [--headless N] [--screenshot file.bmp --screenshot-after N]
```

- No video → `PatternSource` colour bars. Default size: the clip's native size, or 640×360
  for the pattern.
- `--headless N`: no window; run until N output frames, print stats, exit 1 on any
  link/decoder/AXIS error or golden mismatch. Registered with CTest.
- `--screenshot`: run until N output frames, save the rendered window as BMP and exit.
  The window is hidden and the UI is rendered into a target texture with the normal
  renderer, so nothing appears on screen (SDL's offscreen driver needs EGL, which macOS
  doesn't have). Used to check the UI without a human.

### 15.7 Build

- Option `CSI2SIM_BUILD_VIEWER` (default ON at top level). Needs SDL3 found by
  `find_package(SDL3 CONFIG)`; if missing, a warning and the viewer is skipped.
- Dear ImGui v1.91.9b vendored in `third_party/imgui` (core + SDL3 and SDL_Renderer3
  backends; MIT). The SDL_Renderer backend avoids OpenGL, which is deprecated on macOS.
- `csi2sim_add_testbench(... STANDALONE)` (amendment 16): the sources provide `main()`, so
  doctest's main isn't linked and no test is registered.
- Example: `examples/axis_invert/view_axis_invert.cpp`, next to the RTL and testbench it
  shares; CTest runs it with `--headless 3`. Its `main()` catches anything `run_cli`
  throws.
- Resource ownership (amendment 18): SDL init, window, renderer, textures and surfaces,
  and the ImGui context are RAII objects in `viewer.cpp`. `run()` declares them in
  dependency order, so they are released in reverse, after the worker thread joins, on
  every exit path.

### 15.8 Testing

- Unit tests (`csi2sim_viewer_tests`): `inspect_packet` (good / ECC-corrected / CRC-bad /
  truncated), `data_type_name`,
  `LivePainter` against `FrameAssembler`, `to_rgba` reference values, `RepeatSource`
  looping, `Board` versioning.
- Integration: `view_axis_invert --headless` through Verilator with golden compare.
- UI: `--screenshot` render inspected by eye; manual run with a real clip.
- Mutation (2026-11-20): an inverter that flips only the low byte makes `--headless`
  report a golden mismatch and exit 1.

## Amendments

Every change to this design after implementation starts is logged here: what changed,
which section, and why. The affected section is edited in place to match.

| # | Date | Section | Change | Reason |
|---|---|---|---|---|
| 1 | 2026-11-17 | §6.4 | Added `DecoderStats::word_count_errors`: a long packet whose WC differs from the expected line size is counted and skipped. | The original counters had no place for a well-formed packet with the wrong length. It isn't truncated and its CRC can be valid, but it can't be unpacked into the frame. |
| 2 | 2026-11-17 | §6.3 | `FlipHeaderBit` param range is 0..29 (24 data + 6 ECC bits), not 0..31. `FlipHeaderTwoBits` flips `param` and `param+1`. | ECC bits 7:6 are reserved in CSI-2 v1.3 and ignored by the decoder, so flipping them can't produce an observable error. |
| 3 | 2026-11-17 | §8 | Added `AssemblerStats::truncated_frames` and `errors()`. `missing_sof` counts dropped beats, not events. Added `BeatGenerator::frames_sent()`. | A `tuser` mid-frame needed its own counter, because silently restarting would hide a DUT bug. Counting beats is stateless and still non-zero exactly when the problem occurs. |
| 4 | 2026-11-17 | §7 | `PpiConfig::validate()` requires `lp_gap_cycles >= 1`. Added `PpiReceiverStats {bursts, lane_errors}`, with lane errors for a missing sync or inconsistent per-lane byte counts. Added `PpiTransmitter::bursts_sent()/frames_sent()`. | The receiver delimits bursts by all lanes going idle, so with a gap of 0, back-to-back bursts would merge. A receiver fed by RTL also needs a way to report lane-level corruption that the packet decoder can't see. |
| 5 | 2026-11-17 | §5.3 | Defined the `Subprocess` teardown order. An abandoned producer (ffmpeg decoding) is SIGKILLed and reaped before its pipe is closed. A consumer has its stdin closed first, then is reaped. | SIGTERM makes ffmpeg finish "gracefully", and `kill()` is asynchronous. Either way ffmpeg could hit EPIPE and print errors into test logs. |
| 6 | 2026-11-17 | §10 | `csi2sim_add_testbench` no longer uses Verilator's CMake `verilate()`. It runs `verilator --cc --build` at build time and links the resulting `libV<TOP>.a` and `libverilated.a`. Added `DEPENDS`. | Found during mutation testing. `verilate()` fixes the generated-source list at configure time and re-runs Verilator only when its arguments change, but generated file names hash the design contents. After an ordinary RTL edit the build compiled stale files and failed (`no member named '__VstlTriggered'`), and re-running cmake didn't fix it. Verilator's own makefiles always use the correct list. |
| 7 | 2026-11-17 | §9.1 | Added `Component::on_reset()`. `Sim::reset()` drives every component idle and doesn't call `drive()`/`sample()` while reset is asserted. | Without this, a source would present beats during reset, and a DUT with `tready` high in reset (like `axis_video_invert`) would accept and drop them. Also, top-level inputs start random under `randReset(2)`. |
| 8 | 2026-11-17 | §9.1, §10 | `Sim` reads `$CSI2SIM_TRACE` itself when `trace_path` is empty, instead of leaving that to each testbench. Seed and reset randomisation use `VerilatedContext::randSeed/randReset` rather than `+verilator+` plusargs. | Every testbench gets waveforms with no code changes. The context API is the direct equivalent and needs no fake argv. |
| 9 | 2026-11-17 | §5.1, §8, §12 | Testbench overhead target of < 10 ns/cycle missed at 13.4 ns; accepted. Optimisations applied: the AXIS beat generator/assembler work a line at a time (pack/unpack via new `Frame::read_row/write_row`); per-cycle methods are inline in the header; `Frame` caches its row stride. | Profiling showed per-beat format dispatch and cross-TU calls. The fixes took overhead from ~20 to 13.4 ns/cycle. A full simulation cycle costs ~93 ns, so the testbench is ~15% of runtime and hitting 10 ns would gain about 4%; Verilator's `eval()` dominates. Further work isn't worth it now. |
| 10 | 2026-11-17 | §11 | CLI: added `--raw` (raw-frame input) and `--vc`. Defined the `--hex` word layout and gap settings, the `decode -o` output selection, exit codes, and that `decode` treats a `.csi2` file as one burst. | These details were left open in the original sketch and had to be decided to implement it. |
| 11 | 2026-11-17 | §10, §12 | Added the `CSI2SIM_EXAMPLES_TRACE` option; `ppi_loopback` is built once per lane count. Added the `tests/cli_roundtrip.sh` CTest. Mutation results are recorded in §12. | `LANES` is an RTL parameter, so each lane count is a separate Verilated model. Tracing is off by default to keep the benchmark representative. |
| 12 | 2026-11-17 | §10 | `csi2sim_add_testbench` calls `find_package(Threads)` inside the function. Testbenches run with the build directory as their working directory (documented in the README). | Found by building the README example as an external consumer project. Imported targets are directory-scoped, so `Threads::Threads` found in csi2sim's own directory was invisible to the consumer's directory and configure failed. |
| 13 | 2026-11-20 | §2, §3, §10, §13, §15 | Added the viewer: a live GUI showing the camera source, the CSI-2 link (lane waveform, packet log), the AXIS stream into and out of the DUT, and the output with a golden check. New core headers `view/{board,pipeline,image}.hpp`, header-only `sim/video_pipeline.hpp`, optional lib `csi2sim_viewer` (SDL3 + vendored Dear ImGui), example `view_axis_invert`. Refined while implementing: `PipelineConfig` and `run_headless()` live in the core `view/pipeline.hpp` (pure data/logic), `Pipeline::output_frames()` added, and `viewer_main()` gives each DUT a complete `main()`; screenshots use a hidden window. | Requested: see the video being created, streamed to the FPGA, transformed, and the output. Kept beside `sim/` so the core and existing testbenches gain no GUI dependency. |
| 14 | 2026-11-20 | §8, §9.3 | Added `BeatGenerator::wants_frame()` and `AxisVideoSource::hold_frames(bool)`: while held, the source stays idle at a frame boundary instead of asking its `FrameSource` for the next frame. | In the viewer the AXIS source is fed by the CSI-2 RX model, which may not have decoded the next frame yet. `FrameSource::next() == false` means end of stream, so without a hold the source would stop for good. Holding only at frame boundaries keeps frames contiguous. |
| 15 | 2026-11-20 | §7 | Added `PpiReceiver::set_burst_observer()`, called with each merged burst before decoding. | The viewer's packet log needs per-packet headers, ECC and CRC status. The decoder only keeps counters, and re-merging lanes elsewhere would duplicate the receiver. Per burst, so no per-cycle cost. |
| 16 | 2026-11-20 | §10 | `csi2sim_add_testbench(... STANDALONE)`: no doctest main, no CTest registration. | A viewer has its own `main()`. Its headless mode is registered as a test explicitly with arguments. |
| 17 | 2026-12-11 | §2, §3, §10–§13, §15 | Reorganised into one directory per CMake target: `libs/core` (`csi2sim::core`, was `csi2sim::csi2sim`), `libs/sim` (`csi2sim::sim`, header-only), `libs/viewer` (`csi2sim::viewer_model` + `csi2sim::viewer`), `apps/cli`, examples grouped per RTL design, `third_party/CMakeLists.txt`. The viewer's headers moved from `csi2sim/view/` and `csi2sim/sim/video_pipeline.hpp` to `csi2sim/viewer/`, namespace `csi2sim::view` → `csi2sim::viewer`; `run_viewer()`/`viewer_main()` → `viewer::run()`/`viewer::run_cli()`. Executables go to `build/bin/`. Option `CSI2SIM_BUILD_TOOLS` → `CSI2SIM_BUILD_CLI`; test binaries `csi2sim_core_tests` and `csi2sim_viewer_tests` (was one `csi2sim_tests`). | Requested ("reorganize the file structure to be more sane"). One `include/`+`src/` tree mixed three libraries with different dependencies (none, Verilator, SDL), and the viewer was split across `view/` and `sim/`. The viewer model left the core library because it is not core functionality; it is its own SDL-free target, so it is still unit-tested without SDL. |
| 18 | 2026-12-11 | §3, §4, §10, §12, §15 | New conventions from Jason Turner's C++ Coding Standards gist: stock LLVM clang-format (2-space, 80 columns) with enforced braces, `format`/`check-format` targets, pre-commit hook, `.editorconfig`; `m_` private members; include guards instead of `#pragma once`; the gist's warning set on every first-party target with `-Werror` by default; clang-tidy (naming, const-correctness, bugprone, performance, analyzer), optional cppcheck and coverage; RAII for SDL handles, the SDL/ImGui sessions and `std::FILE`; no function-static mutable state. Behaviour changes found on the way: `run()` leaked the renderer and window and skipped `SDL_Quit` when the render target failed, and skipped all teardown if the factory threw; `RawFileSource`/`RawFileSink` were copyable and would have closed one `FILE*` twice; `viewer::data_type_name()` returns `std::string` (was a `thread_local` buffer); `FfmpegSink`'s destructor reports a failed close on stderr instead of swallowing it; pixel and size offsets are computed in `size_t`. The pre-commit hook was first designed to format the staged files, then made check-only, because `git clang-format --staged --force` overwrites unstaged edits. Exceptions: no `t_` parameter prefix, `kPascalCase` constants instead of ALL_CAPS (user's choice). | Requested ("add autoformatting with clang, follow industry conventions … follow best C++ practices as described here"). The previous 4-space/100-column/left-pointer style was a custom variant of LLVM; the stock style needs no explanation and matches the gist's 2-space rule. |
| 19 | 2026-12-11 | §2, §3 | Added an architecture diagram, `docs/architecture.png` (with `.svg`), drawn by `docs/architecture.py`. It replaces the ASCII layer drawing in §2. | Requested ("create a diagram with the architecture of the codebase and save it as an image in a docs folder"). Graphviz was tried first, but its automatic layout routed long edges around the clusters and left dead space. An explicit grid keeps every arrow short and readable. |
