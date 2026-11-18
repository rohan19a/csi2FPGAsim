// Live GUI for a viewer::Pipeline (DESIGN §15.4–15.6): SDL3 window +
// SDL_Renderer + Dear ImGui on the main thread, simulation on one worker
// thread.

#include "csi2sim/viewer/viewer.hpp"

#include "csi2sim/error.hpp"
#include "csi2sim/viewer/image.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <ranges>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace csi2sim::viewer {

namespace {

using Clock = std::chrono::steady_clock;

double seconds_since(Clock::time_point t) {
  return std::chrono::duration<double>(Clock::now() - t).count();
}

// ---- worker thread ----------------------------------------------------------

/// Runs the pipeline in chunks, applies Controls between chunks, publishes
/// snapshots.
class Worker {
public:
  Worker(Board &board, PipelineFactory make)
      : m_board(board), m_make(std::move(make)) {
    m_thread = std::thread([this] { loop(); });
  }
  ~Worker() {
    m_board.update_controls([](Controls &c) { c.quit = true; });
    m_thread.join();
  }

private:
  static constexpr uint64_t kChunk = 20000; // cycles between control checks
  static constexpr double kPublishPeriod = 1.0 / 60;

  void rebuild() {
    m_pipe.reset(); // destroy the old Verilator model first
    m_error.clear();
    try {
      m_pipe = m_make();
    } catch (const std::exception &e) {
      m_error = e.what();
    }
    m_knob_gen = ~uint64_t{0};
    m_rate_cycles = 0;
    m_rate_t0 = Clock::now();
    m_measured = 0;
  }

  void publish(bool running) {
    m_board.publish([&](Snapshot &s) {
      if (m_pipe) {
        try {
          m_pipe->publish(s);
        } catch (const std::exception &e) {
          m_error = e.what();
        }
      }
      s.cycles_per_second = m_measured;
      s.running = running;
      s.error = m_error;
    });
    m_last_publish = Clock::now();
  }

  void loop() {
    rebuild();
    publish(false);
    auto last_tick = Clock::now();
    double budget = 0;
    for (;;) {
      Controls c = m_board.controls();
      if (c.quit) {
        return;
      }
      if (c.restart) {
        m_board.update_controls([](Controls &k) { k.restart = false; });
        rebuild();
        publish(false);
        continue;
      }
      if (m_pipe && c.generation != m_knob_gen && !c.knobs.empty()) {
        m_pipe->set_knobs(c.knobs);
        m_knob_gen = c.generation;
      }

      const bool live = m_pipe && m_error.empty() && !m_pipe->done();
      const bool stepping =
          !c.running && (c.step_frames > 0 || c.step_cycles > 0);
      if (!live || (!c.running && !stepping)) {
        if (seconds_since(m_last_publish) > (live ? 0.1 : 0.25)) {
          publish(false);
        }
        if (!live && (c.step_frames || c.step_cycles)) {
          m_board.update_controls(
              [](Controls &k) { k.step_frames = 0, k.step_cycles = 0; });
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        last_tick = Clock::now();
        budget = 0;
        continue;
      }

      uint64_t chunk = kChunk;
      bool stop_on_frame = false;
      if (stepping) {
        if (c.step_cycles > 0) {
          chunk = std::min(chunk, c.step_cycles);
        } else {
          stop_on_frame = true;
        }
      }
      const auto now = Clock::now();
      if (c.cycles_per_second > 0) {
        const double dt =
            std::chrono::duration<double>(now - last_tick).count();
        budget = std::min(budget + c.cycles_per_second * dt,
                          std::max(c.cycles_per_second * 0.05, 1.0));
        chunk = std::min<uint64_t>(chunk, static_cast<uint64_t>(budget));
      }
      last_tick = now;
      if (chunk == 0) {
        if (seconds_since(m_last_publish) > kPublishPeriod) {
          publish(true);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        continue;
      }

      const uint64_t frames0 = m_pipe->output_frames();
      uint64_t ran = 0;
      try {
        ran = m_pipe->run(chunk, stop_on_frame);
      } catch (const std::exception &e) {
        m_error = e.what();
      }
      budget -= static_cast<double>(ran);
      m_rate_cycles += ran;

      if (stepping) {
        const bool frame_done = m_pipe->output_frames() != frames0;
        m_board.update_controls([&](Controls &k) {
          if (k.step_cycles > 0) {
            k.step_cycles -= std::min(k.step_cycles, ran);
          } else if (frame_done && k.step_frames > 0) {
            --k.step_frames;
          }
        });
      }

      const double rt = seconds_since(m_rate_t0);
      if (rt > 0.2) {
        m_measured = static_cast<double>(m_rate_cycles) / rt;
        m_rate_cycles = 0;
        m_rate_t0 = Clock::now();
      }
      if (stepping || seconds_since(m_last_publish) > kPublishPeriod) {
        publish(c.running);
      }
    }
  }

  Board &m_board;
  PipelineFactory m_make;
  std::unique_ptr<Pipeline> m_pipe;
  std::string m_error;
  uint64_t m_knob_gen = ~uint64_t{0};
  uint64_t m_rate_cycles = 0;
  Clock::time_point m_rate_t0 = Clock::now(), m_last_publish = Clock::now();
  double m_measured = 0;
  std::thread m_thread; // last: starts after everything above is initialised
};

// ---- SDL / ImGui ownership --------------------------------------------------

struct SdlDeleter {
  void operator()(SDL_Window *w) const noexcept { SDL_DestroyWindow(w); }
  void operator()(SDL_Renderer *r) const noexcept { SDL_DestroyRenderer(r); }
  void operator()(SDL_Texture *t) const noexcept { SDL_DestroyTexture(t); }
  void operator()(SDL_Surface *s) const noexcept { SDL_DestroySurface(s); }
};
template <class T> using SdlPtr = std::unique_ptr<T, SdlDeleter>;

/// SDL_Init(VIDEO) for the lifetime of the object.
class SdlSession {
public:
  SdlSession() : m_ok(SDL_Init(SDL_INIT_VIDEO)) {}
  ~SdlSession() {
    if (m_ok) {
      SDL_Quit();
    }
  }
  SdlSession(const SdlSession &) = delete;
  SdlSession &operator=(const SdlSession &) = delete;
  SdlSession(SdlSession &&) = delete;
  SdlSession &operator=(SdlSession &&) = delete;

  explicit operator bool() const { return m_ok; }

private:
  bool m_ok;
};

/// A Dear ImGui context with its SDL3 platform and SDL_Renderer backends.
class ImGuiSession {
public:
  ImGuiSession(SDL_Window *window, SDL_Renderer *renderer) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);
  }
  ~ImGuiSession() {
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
  }
  ImGuiSession(const ImGuiSession &) = delete;
  ImGuiSession &operator=(const ImGuiSession &) = delete;
  ImGuiSession(ImGuiSession &&) = delete;
  ImGuiSession &operator=(ImGuiSession &&) = delete;
};

// ---- textures ---------------------------------------------------------------

struct Texture {
  SdlPtr<SDL_Texture> tex;
  int w = 0, h = 0;
  uint64_t version = ~uint64_t{0};
  std::vector<uint8_t> rgba;

  void update(SDL_Renderer *r, const Image &img) {
    const FrameFormat &f = img.frame.format();
    if (f.width == 0 || img.version == version) {
      return;
    }
    to_rgba(img.frame, rgba);
    if (!tex || std::cmp_not_equal(w, f.width) ||
        std::cmp_not_equal(h, f.height)) {
      w = static_cast<int>(f.width);
      h = static_cast<int>(f.height);
      tex.reset(SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32,
                                  SDL_TEXTUREACCESS_STREAMING, w, h));
    }
    if (tex) {
      SDL_UpdateTexture(tex.get(), nullptr, rgba.data(), w * 4);
    }
    version = img.version;
  }
};

// ---- drawing helpers --------------------------------------------------------

constexpr ImU32 kGreen = IM_COL32(80, 220, 120, 255);
constexpr ImU32 kDim = IM_COL32(110, 110, 120, 255);
constexpr ImU32 kBus = IM_COL32(70, 140, 230, 255);
constexpr ImU32 kBusStall = IM_COL32(220, 150, 60, 255);
constexpr ImU32 kSync = IM_COL32(230, 90, 200, 255);
constexpr ImU32 kGrid = IM_COL32(255, 255, 255, 24);
constexpr ImVec4 kOk{0.35f, 0.85f, 0.45f, 1};
constexpr ImVec4 kBad{1.0f, 0.35f, 0.3f, 1};
constexpr ImVec4 kWarn{1.0f, 0.75f, 0.3f, 1};
constexpr ImVec4 kMuted{0.6f, 0.6f, 0.65f, 1};

/// One waveform row. Bus state: 0 idle, 1 active without data, 2 data
/// (stalled/plain), 3 data highlighted (handshake / sync).
struct WaveRow {
  std::string label;
  bool bus = false;
  int hex_digits = 2;
  ImU32 color = kGreen, color_hi = kGreen;
  std::function<uint64_t(const CycleSample &)> value;
  std::function<int(const CycleSample &)> state; // bus only
};

int hex_digits_for(uint32_t bits) {
  return std::max(1, static_cast<int>((bits + 3) / 4));
}

/// Draws `rows` for samples wave[first, first + n), filling the available
/// width.
void draw_waves(const char *id, const std::vector<CycleSample> &wave,
                size_t first, size_t n, const std::vector<WaveRow> &rows,
                int *scroll, int window, bool can_scroll) {
  ImGui::PushID(id);
  const float row_h = ImGui::GetTextLineHeight() * 1.45f;
  const float label_w = ImGui::CalcTextSize("m_axis tvalid  ").x;
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const float width = std::max(50.0f, ImGui::GetContentRegionAvail().x);
  const float axis_h = ImGui::GetTextLineHeight() + 4;
  const float height = row_h * static_cast<float>(rows.size()) + axis_h;
  ImGui::InvisibleButton("wave", ImVec2(width, height));
  const bool hovered = ImGui::IsItemHovered();
  ImDrawList *dl = ImGui::GetWindowDrawList();

  const float x0 = origin.x + label_w, x1 = origin.x + width;
  const float px = (x1 - x0) / static_cast<float>(std::max(window, 1));
  // Right-align: the newest sample is at the right edge even with a short
  // history.
  const float xs = x1 - px * static_cast<float>(n);

  // Time axis + grid.
  if (n > 0) {
    static constexpr std::array<uint64_t, 19> kSteps = {
        1,    2,    5,     10,    20,    50,     100,    200,    500,    1000,
        2000, 5000, 10000, 20000, 50000, 100000, 200000, 500000, 1000000};
    uint64_t step = kSteps[0];
    for (const uint64_t st : kSteps) {
      step = st;
      if (px * static_cast<float>(st) >= 70) {
        break;
      }
    }
    const float ty = origin.y + row_h * static_cast<float>(rows.size());
    for (size_t i = 0; i < n; ++i) {
      const uint64_t cyc = wave[first + i].cycle;
      if (cyc % step != 0) {
        continue;
      }
      const float x = xs + px * static_cast<float>(i);
      dl->AddLine({x, origin.y}, {x, ty}, kGrid);
      char buf[32];
      std::snprintf(buf, sizeof buf, "%llu",
                    static_cast<unsigned long long>(cyc));
      dl->AddText({x + 2, ty + 1}, kDim, buf);
    }
  }

  for (size_t r = 0; r < rows.size(); ++r) {
    const WaveRow &row = rows[r];
    const float top = origin.y + row_h * static_cast<float>(r) + 3,
                bot = origin.y + row_h * static_cast<float>(r + 1) - 3;
    const float mid = 0.5f * (top + bot);
    dl->AddText({origin.x, top}, IM_COL32(210, 210, 215, 255),
                row.label.c_str());
    dl->PushClipRect({x0, origin.y}, {x1, origin.y + height}, true);
    if (!row.bus) {
      int prev = -1;
      for (size_t i = 0; i < n; ++i) {
        const int v = row.value(wave[first + i]) ? 1 : 0;
        const float a = xs + px * static_cast<float>(i), b = a + px;
        const float y = v ? top : bot;
        if (prev >= 0 && prev != v) {
          dl->AddLine({a, top}, {a, bot}, row.color);
        }
        dl->AddLine({a, y}, {b, y}, row.color, 1.5f);
        prev = v;
      }
    } else {
      size_t i = 0;
      while (i < n) {
        const int st = row.state(wave[first + i]);
        const uint64_t v = st >= 2 ? row.value(wave[first + i]) : 0;
        size_t j = i + 1;
        while (j < n) {
          const int st2 = row.state(wave[first + j]);
          if (st2 != st || (st >= 2 && row.value(wave[first + j]) != v)) {
            break;
          }
          ++j;
        }
        const float a = xs + px * static_cast<float>(i),
                    b = xs + px * static_cast<float>(j);
        if (st == 0) {
          dl->AddLine({a, mid}, {b, mid}, kDim);
        } else if (st == 1) {
          dl->AddRect({a + 0.5f, top}, {b - 0.5f, bot}, kDim);
        } else {
          const ImU32 col = st == 3 ? row.color_hi : row.color;
          const float s = std::min(3.0f, 0.3f * (b - a));
          const ImVec2 hexagon[6] = {{a, mid}, {a + s, top}, {b - s, top},
                                     {b, mid}, {b - s, bot}, {a + s, bot}};
          dl->AddConvexPolyFilled(hexagon, 6, (col & 0x00FFFFFF) | 0x60000000);
          dl->AddPolyline(hexagon, 6, col, ImDrawFlags_Closed, 1.0f);
          char buf[24];
          std::snprintf(buf, sizeof buf, "%0*llX", row.hex_digits,
                        static_cast<unsigned long long>(v));
          const ImVec2 ts = ImGui::CalcTextSize(buf);
          if (ts.x + 2 * s + 2 < b - a) {
            dl->AddText({0.5f * (a + b - ts.x), mid - 0.5f * ts.y},
                        IM_COL32(240, 240, 245, 255), buf);
          }
        }
        i = j;
      }
    }
    dl->PopClipRect();
  }

  // Hover cursor + tooltip; mouse wheel scrolls back through history.
  if (hovered && n > 0) {
    const ImVec2 m = ImGui::GetIO().MousePos;
    if (m.x >= xs && m.x < x1) {
      const size_t i = std::min(n - 1, static_cast<size_t>((m.x - xs) / px));
      const float cx = xs + px * (static_cast<float>(i) + 0.5f);
      dl->AddLine({cx, origin.y},
                  {cx, origin.y + row_h * static_cast<float>(rows.size())},
                  IM_COL32(255, 255, 255, 110));
      const CycleSample &c = wave[first + i];
      ImGui::BeginTooltip();
      ImGui::Text("cycle %llu", static_cast<unsigned long long>(c.cycle));
      ImGui::Separator();
      for (const WaveRow &row : rows) {
        if (!row.bus) {
          ImGui::Text("%-16s %d", row.label.c_str(), row.value(c) ? 1 : 0);
        } else {
          const int st = row.state(c);
          if (st >= 2) {
            ImGui::Text("%-16s %0*llX", row.label.c_str(), row.hex_digits,
                        static_cast<unsigned long long>(row.value(c)));
          } else {
            ImGui::Text("%-16s %s", row.label.c_str(),
                        st == 1 ? "(no data)" : "-");
          }
        }
      }
      ImGui::EndTooltip();
    }
    if (can_scroll && ImGui::GetIO().MouseWheel != 0) {
      const int delta =
          std::max(1, window / 8) * (ImGui::GetIO().MouseWheel > 0 ? 1 : -1);
      *scroll = std::max(0, *scroll + delta);
    }
  }
  ImGui::PopID();
}

void header(const char *title, const char *tip) {
  ImGui::TextUnformatted(title);
  ImGui::SameLine();
  ImGui::TextDisabled("(?)");
  if (ImGui::BeginItemTooltip()) {
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 34.0f);
    ImGui::TextUnformatted(tip);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
  }
}

/// Image fitted into `size` keeping aspect; optional line marker. Returns drawn
/// height.
void draw_image(const Texture &t, ImVec2 size, int marker_line) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImDrawList *dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(p, {p.x + size.x, p.y + size.y}, IM_COL32(18, 18, 22, 255));
  if (t.tex && t.w > 0 && t.h > 0) {
    const float s = std::min(size.x / static_cast<float>(t.w),
                             size.y / static_cast<float>(t.h));
    const ImVec2 d{static_cast<float>(t.w) * s, static_cast<float>(t.h) * s};
    const ImVec2 o{p.x + 0.5f * (size.x - d.x), p.y + 0.5f * (size.y - d.y)};
    dl->AddImage(
        static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(t.tex.get())), o,
        {o.x + d.x, o.y + d.y});
    if (marker_line >= 0 && marker_line < t.h) {
      const float y = o.y + (static_cast<float>(marker_line) + 0.5f) * s;
      dl->AddLine({o.x - 6, y}, {o.x + d.x + 6, y}, IM_COL32(255, 220, 60, 200),
                  1.5f);
      dl->AddTriangleFilled({o.x - 8, y - 4}, {o.x - 8, y + 4}, {o.x - 2, y},
                            IM_COL32(255, 220, 60, 255));
    }
  } else {
    const char *txt = "waiting for first frame...";
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    dl->AddText({p.x + 0.5f * (size.x - ts.x), p.y + 0.5f * (size.y - ts.y)},
                kDim, txt);
  }
  ImGui::Dummy(size);
}

void arrow(ImVec2 a, float w, float y) {
  ImDrawList *dl = ImGui::GetWindowDrawList();
  const ImU32 col = IM_COL32(150, 150, 160, 255);
  dl->AddLine({a.x + 4, y}, {a.x + w - 6, y}, col, 2);
  dl->AddTriangleFilled({a.x + w - 10, y - 5}, {a.x + w - 10, y + 5},
                        {a.x + w - 2, y}, col);
}

std::string fmt_count(uint64_t v) {
  char buf[32];
  if (v >= 10'000'000) {
    std::snprintf(buf, sizeof buf, "%.1fM", static_cast<double>(v) / 1e6);
  } else if (v >= 10'000) {
    std::snprintf(buf, sizeof buf, "%.1fk", static_cast<double>(v) / 1e3);
  } else {
    std::snprintf(buf, sizeof buf, "%llu", static_cast<unsigned long long>(v));
  }
  return buf;
}

void stat_line(const char *name, uint64_t v, bool is_error) {
  ImGui::TextColored(kMuted, "%s", name);
  ImGui::SameLine(ImGui::GetFontSize() * 9.5f);
  if (is_error) {
    ImGui::TextColored(v ? kBad : kOk, "%llu",
                       static_cast<unsigned long long>(v));
  } else {
    ImGui::Text("%s", fmt_count(v).c_str());
  }
}

// ---- tooltips (what each stage is in hardware) ------------------------------

constexpr const char *kTipSource =
    "What the image sensor captures. Frames come from ffmpeg (or a test "
    "pattern). The camera model packs each line into a CSI-2 long packet "
    "(FS, LS, line, LE ... FE), adds ECC and CRC, and spreads the bytes "
    "round-robin over the D-PHY lanes.";
constexpr const char *kTipLink =
    "The CSI-2 link at the D-PHY PPI level, as a receiver's PHY presents it. "
    "Per lane: grey line = LP (low power, between bursts), outline = HS "
    "burst lead/trail, box = a byte, magenta = first byte of a burst "
    "(RxSyncHS). Each packet is one HS burst.";
constexpr const char *kTipPackets =
    "Packets the CSI-2 RX model received, newest first. ECC fixes single-bit "
    "header errors; CRC protects the line payload.";
constexpr const char *kTipDutIn =
    "The CSI-2 RX model (stands in for AMD's MIPI CSI-2 RX Subsystem on the "
    "KV260) checks ECC/CRC, unpacks pixels and hands whole frames to the "
    "AXI4-Stream source, which drives s_axis_* of your RTL. Pixels appear "
    "here as your RTL accepts them (tvalid && tready).";
constexpr const char *kTipDutOut =
    "Pixels appear here as your RTL emits them on m_axis_* and the sink "
    "accepts them. Each finished frame is checked against the reference model.";
constexpr const char *kTipAxis =
    "Both AXI4-Stream ports of your RTL. tuser = start of frame, tlast = end "
    "of line. Blue tdata = transfer (tvalid && tready); orange = offered but "
    "stalled (backpressure).";

// ---- the window -------------------------------------------------------------

class Ui {
public:
  Ui(Board &board, ViewerOptions opts)
      : m_board(board), m_opts(std::move(opts)) {}

  void draw(SDL_Renderer *r) {
    m_board.read_if_newer(m_snap);
    m_tex_source.update(r, m_snap.source);
    m_tex_in.update(r, m_snap.dut_in);
    m_tex_out.update(r, m_snap.dut_out);
    if (m_knob_req.size() != m_snap.knobs.size()) {
      m_knob_req.clear();
      for (const auto &k : m_snap.knobs) {
        m_knob_req.push_back(k.value);
      }
    }
    if (m_snap.running) {
      m_scroll = 0;
    }

    const ImGuiViewport *vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    toolbar();
    ImGui::Separator();
    const float avail = ImGui::GetContentRegionAvail().y;
    const float sp = ImGui::GetStyle().ItemSpacing.y;
    images(avail * 0.44f - sp);
    link(avail * 0.25f - sp);
    axis(ImGui::GetContentRegionAvail().y);
    ImGui::End();
    keys();
  }

  const Snapshot &snapshot() const { return m_snap; }

private:
  void keys() {
    if (ImGui::GetIO().WantTextInput) {
      return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
      m_board.update_controls([](Controls &c) { c.running = !c.running; });
    }
    if (!m_snap.running && ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
      m_board.update_controls([](Controls &c) { ++c.step_frames; });
    }
    if (!m_snap.running && ImGui::IsKeyPressed(ImGuiKey_Period)) {
      m_board.update_controls([](Controls &c) { ++c.step_cycles; });
    }
  }

  void toolbar() {
    const Controls c = m_board.controls();
    const float bw = ImGui::GetFontSize() * 6;
    if (ImGui::Button(c.running ? "Pause" : "Run", {bw, 0})) {
      m_board.update_controls([](Controls &k) { k.running = !k.running; });
    }
    ImGui::SetItemTooltip("Space");
    ImGui::SameLine();
    ImGui::BeginDisabled(c.running || m_snap.done);
    if (ImGui::Button("Step frame")) {
      m_board.update_controls([](Controls &k) { ++k.step_frames; });
    }
    ImGui::SetItemTooltip(
        "Run until the next output frame completes (Right arrow)");
    ImGui::SameLine();
    if (ImGui::Button("+1 cycle")) {
      m_board.update_controls([](Controls &k) { ++k.step_cycles; });
    }
    ImGui::SetItemTooltip("Period key");
    ImGui::SameLine();
    if (ImGui::Button("+100")) {
      m_board.update_controls([](Controls &k) { k.step_cycles += 100; });
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Restart")) {
      m_scroll = 0;
      m_board.update_controls([](Controls &k) { k.restart = true; });
    }

    ImGui::SameLine(0, ImGui::GetFontSize() * 1.5f);
    bool limit = c.cycles_per_second > 0;
    if (ImGui::Checkbox("Limit speed", &limit)) {
      m_board.update_controls(
          [&](Controls &k) { k.cycles_per_second = limit ? m_speed : 0; });
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 11);
    ImGui::BeginDisabled(!limit);
    if (ImGui::SliderFloat("##speed", &m_speed, 10.0f, 2e7f, "%.0f cyc/s",
                           ImGuiSliderFlags_Logarithmic)) {
      m_board.update_controls(
          [&](Controls &k) { k.cycles_per_second = m_speed; });
    }
    ImGui::EndDisabled();

    if (!m_snap.knobs.empty()) {
      ImGui::SameLine(0, ImGui::GetFontSize() * 1.5f);
      ImGui::TextColored(kMuted, "DUT:");
      for (size_t i = 0; i < m_snap.knobs.size(); ++i) {
        const Knob &k = m_snap.knobs[i];
        ImGui::SameLine();
        bool changed = false;
        if (k.max == 1 && k.min == 0) {
          bool b = m_knob_req[i] != 0;
          changed = ImGui::Checkbox(k.name.c_str(), &b);
          m_knob_req[i] = b;
        } else {
          ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
          changed =
              ImGui::SliderInt(k.name.c_str(), &m_knob_req[i], k.min, k.max);
        }
        ImGui::SetItemTooltip("Takes effect at the next input frame boundary");
        if (changed) {
          m_board.update_controls(
              [&](Controls &ctl) { ctl.knobs = m_knob_req; });
        }
      }
    }

    // Status, right-aligned.
    char status[256];
    const char *state = !m_snap.error.empty() ? "ERROR"
                        : m_snap.done         ? "finished"
                        : m_snap.running      ? "running"
                                              : "paused";
    std::snprintf(status, sizeof status, "cycle %s   %.2f Mcyc/s   %s",
                  fmt_count(m_snap.cycle).c_str(),
                  m_snap.cycles_per_second / 1e6, state);
    const uint64_t errs = m_snap.errors();
    char err[64];
    std::snprintf(err, sizeof err, "   %llu errors",
                  static_cast<unsigned long long>(errs));
    const float w = ImGui::CalcTextSize(status).x + ImGui::CalcTextSize(err).x;
    const float right =
        ImGui::GetWindowWidth() - ImGui::GetStyle().WindowPadding.x;
    ImGui::SameLine();
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 20, right - w));
    ImGui::TextUnformatted(status);
    ImGui::SameLine(0, 0);
    ImGui::TextColored(errs ? kBad : kOk, "%s", err);
    if (!m_snap.error.empty()) {
      ImGui::TextColored(kBad, "simulation error: %s", m_snap.error.c_str());
    }
  }

  void images(float h) {
    const float sp = ImGui::GetStyle().ItemSpacing.x;
    const float arrow_w = ImGui::GetFontSize() * 2.2f;
    const float full = ImGui::GetContentRegionAvail().x;
    const float w = (full - 2 * arrow_w - 4 * sp) / 3;
    const float img_h = h - 2.6f * ImGui::GetFrameHeightWithSpacing();
    const FrameFormat &f = m_snap.source.frame.format();

    auto column = [&](int i, auto &&body) {
      ImGui::BeginChild(i == 0   ? "img0"
                        : i == 1 ? "img1"
                                 : "img2",
                        {w, h}, ImGuiChildFlags_None,
                        ImGuiWindowFlags_NoScrollbar);
      body();
      ImGui::EndChild();
    };
    auto gap = [&](const char *label) {
      ImGui::SameLine();
      const ImVec2 p = ImGui::GetCursorScreenPos();
      arrow(p, arrow_w, p.y + 0.5f * h);
      const ImVec2 ts = ImGui::CalcTextSize(label);
      ImGui::GetWindowDrawList()->AddText(
          {p.x + 0.5f * (arrow_w - ts.x), p.y + 0.5f * h + 6}, kDim, label);
      ImGui::Dummy({arrow_w, h});
      ImGui::SameLine();
    };

    column(0, [&] {
      header("1  Camera source", kTipSource);
      if (f.width) {
        ImGui::TextColored(kMuted, "frame %llu   %ux%u %s",
                           static_cast<unsigned long long>(m_snap.source.index),
                           f.width, f.height,
                           std::string(to_string(f.format)).c_str());
      } else {
        ImGui::TextColored(kMuted, "-");
      }
      draw_image(m_tex_source, {w, img_h}, -1);
    });
    gap("CSI-2");
    column(1, [&] {
      header("2  Into your RTL (s_axis)", kTipDutIn);
      ImGui::TextColored(kMuted, "frame %llu   line %u",
                         static_cast<unsigned long long>(m_snap.dut_in.index),
                         m_snap.dut_in.line);
      draw_image(m_tex_in, {w, img_h}, static_cast<int>(m_snap.dut_in.line));
    });
    gap("RTL");
    column(2, [&] {
      header("3  RTL output (m_axis)", kTipDutOut);
      const GoldenStats &g = m_snap.golden;
      ImGui::TextColored(kMuted, "frame %llu   line %u   ",
                         static_cast<unsigned long long>(m_snap.dut_out.index),
                         m_snap.dut_out.line);
      ImGui::SameLine(0, 0);
      if (!g.enabled) {
        ImGui::TextColored(kMuted, "no reference model");
      } else if (g.checked == 0) {
        ImGui::TextColored(kMuted, "reference: waiting");
      } else if (g.mismatched == 0) {
        ImGui::TextColored(kOk, "matches reference (%llu/%llu)",
                           static_cast<unsigned long long>(g.checked),
                           static_cast<unsigned long long>(g.checked));
      } else {
        ImGui::TextColored(kBad, "MISMATCH %llu/%llu",
                           static_cast<unsigned long long>(g.mismatched),
                           static_cast<unsigned long long>(g.checked));
      }
      if (g.mismatched && ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "last bad: camera frame %llu, %llu pixels differ, first at "
            "(%u,%u) expected 0x%X got 0x%X",
            static_cast<unsigned long long>(g.last_bad_frame),
            static_cast<unsigned long long>(g.last.mismatches), g.last.first_x,
            g.last.first_y, g.last.expected, g.last.actual);
      }
      draw_image(m_tex_out, {w, img_h}, static_cast<int>(m_snap.dut_out.line));
    });
  }

  void window_controls() {
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
    ImGui::SliderInt("cycles shown", &m_window, 16, 2048, "%d",
                     ImGuiSliderFlags_Logarithmic);
    if (!m_snap.running && !m_snap.wave.empty()) {
      ImGui::SameLine();
      ImGui::TextColored(
          kMuted,
          m_scroll ? "%d cycles back (wheel to scroll)"
                   : "paused: scroll the wheel over a waveform to go back",
          m_scroll);
    }
  }

  void visible(size_t &first, size_t &n) {
    const size_t total = m_snap.wave.size();
    const auto win = static_cast<size_t>(m_window);
    m_scroll = static_cast<int>(std::min<size_t>(
        static_cast<size_t>(m_scroll), total > win ? total - win : 0));
    n = std::min(win, total);
    first = total - n - static_cast<size_t>(m_scroll);
  }

  void link(float h) {
    const float full = ImGui::GetContentRegionAvail().x;
    const float log_w = std::max(ImGui::GetFontSize() * 24, full * 0.32f);
    ImGui::BeginChild("link",
                      {full - log_w - ImGui::GetStyle().ItemSpacing.x, h},
                      ImGuiChildFlags_Borders);
    char title[96];
    std::snprintf(title, sizeof title,
                  "CSI-2 link: D-PHY PPI, %u lane%s, 1 byte/lane/cycle",
                  m_snap.lanes, m_snap.lanes == 1 ? "" : "s");
    header(title, kTipLink);
    ImGui::SameLine(0, 30);
    window_controls();
    std::vector<WaveRow> rows;
    for (uint32_t i = 0; i < m_snap.lanes; ++i) {
      WaveRow r;
      r.label = "lane " + std::to_string(i);
      r.bus = true;
      r.color = kBus;
      r.color_hi = kSync;
      r.value = [i](const CycleSample &c) {
        return static_cast<uint64_t>(c.lanes.data >> (8 * i)) & 0xFF;
      };
      r.state = [i](const CycleSample &c) {
        if (!(c.lanes.active >> i & 1)) {
          return 0;
        }
        if (!(c.lanes.valid >> i & 1)) {
          return 1;
        }
        return (c.lanes.sync >> i & 1) ? 3 : 2;
      };
      rows.push_back(std::move(r));
    }
    size_t first, n;
    visible(first, n);
    draw_waves("lanes", m_snap.wave, first, n, rows, &m_scroll, m_window,
               !m_snap.running);
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("packets", {log_w, h}, ImGuiChildFlags_Borders);
    header("Packets received", kTipPackets);
    const LinkStats &l = m_snap.link;
    ImGui::TextColored(
        kMuted, "sent %s frames / %s bursts   RX queue %u/%u   dropped %s",
        fmt_count(l.frames_sent).c_str(), fmt_count(l.bursts_sent).c_str(),
        l.queue_depth, l.queue_capacity, fmt_count(l.dropped_frames).c_str());
    if (ImGui::BeginTable("pk", 6,
                          ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_BordersInnerV |
                              ImGuiTableFlags_SizingStretchProp)) {
      ImGui::TableSetupScrollFreeze(0, 1);
      ImGui::TableSetupColumn("cycle");
      ImGui::TableSetupColumn("VC");
      ImGui::TableSetupColumn("type");
      ImGui::TableSetupColumn("WC");
      ImGui::TableSetupColumn("ECC");
      ImGui::TableSetupColumn("CRC");
      ImGui::TableHeadersRow();
      for (auto &p : std::views::reverse(m_snap.packets)) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::Text("%llu", static_cast<unsigned long long>(p.cycle));
        ImGui::TableNextColumn();
        ImGui::Text("%u", p.header.vc);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(data_type_name(p.header.dt).c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%u", p.header.wc);
        ImGui::TableNextColumn();
        if (p.ecc == csi2::EccResult::Ok) {
          ImGui::TextColored(kOk, "ok");
        } else if (p.ecc == csi2::EccResult::Corrected) {
          ImGui::TextColored(kWarn, "fixed");
        } else {
          ImGui::TextColored(kBad, "BAD");
        }
        ImGui::TableNextColumn();
        if (p.truncated) {
          ImGui::TextColored(kBad, "short");
        } else if (!p.long_packet) {
          ImGui::TextColored(kMuted, "-");
        } else if (p.crc_ok) {
          ImGui::TextColored(kOk, "ok");
        } else {
          ImGui::TextColored(kBad, "BAD");
        }
      }
      ImGui::EndTable();
    }
    ImGui::EndChild();
  }

  void axis(float h) {
    const float full = ImGui::GetContentRegionAvail().x;
    const float stats_w = std::max(ImGui::GetFontSize() * 24, full * 0.32f);
    ImGui::BeginChild("axis",
                      {full - stats_w - ImGui::GetStyle().ItemSpacing.x, h},
                      ImGuiChildFlags_Borders);
    char title[96];
    std::snprintf(title, sizeof title,
                  "AXI4-Stream video at your RTL (%u-bit tdata)",
                  m_snap.tdata_bits);
    header(title, kTipAxis);
    const int digits =
        hex_digits_for(m_snap.tdata_bits ? m_snap.tdata_bits : 16);
    auto bit = [](std::string name, auto get) {
      WaveRow r;
      r.label = std::move(name);
      r.value = get;
      return r;
    };
    auto bus = [&](std::string name, bool in) {
      WaveRow r;
      r.label = std::move(name);
      r.bus = true;
      r.hex_digits = digits;
      r.color = kBusStall;
      r.color_hi = kBus;
      r.value = [in](const CycleSample &c) {
        return in ? c.in.data : c.out.data;
      };
      r.state = [in](const CycleSample &c) {
        const AxisSample &a = in ? c.in : c.out;
        return !a.valid ? 0 : a.ready ? 3 : 2;
      };
      return r;
    };
    std::vector<WaveRow> rows;
    rows.push_back(
        bit("s_axis tvalid", [](const CycleSample &c) { return c.in.valid; }));
    rows.push_back(
        bit("s_axis tready", [](const CycleSample &c) { return c.in.ready; }));
    rows.push_back(
        bit("s_axis tuser", [](const CycleSample &c) { return c.in.user; }));
    rows.push_back(
        bit("s_axis tlast", [](const CycleSample &c) { return c.in.last; }));
    rows.push_back(bus("s_axis tdata", true));
    rows.push_back(
        bit("m_axis tvalid", [](const CycleSample &c) { return c.out.valid; }));
    rows.push_back(
        bit("m_axis tready", [](const CycleSample &c) { return c.out.ready; }));
    rows.push_back(
        bit("m_axis tuser", [](const CycleSample &c) { return c.out.user; }));
    rows.push_back(
        bit("m_axis tlast", [](const CycleSample &c) { return c.out.last; }));
    rows.push_back(bus("m_axis tdata", false));
    size_t first, n;
    visible(first, n);
    draw_waves("axis", m_snap.wave, first, n, rows, &m_scroll, m_window,
               !m_snap.running);
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("stats", {stats_w, h}, ImGuiChildFlags_Borders);
    ImGui::TextUnformatted("Checks");
    ImGui::Separator();
    const AxisStats &a = m_snap.axis;
    const csi2::DecoderStats &d = m_snap.decoder;
    auto pct = [](uint64_t part, uint64_t whole) {
      return whole ? 100.0 * static_cast<double>(part) /
                         static_cast<double>(whole)
                   : 0.0;
    };
    if (ImGui::BeginTable("st", 2, ImGuiTableFlags_SizingStretchSame)) {
      ImGui::TableNextColumn();
      ImGui::TextColored(kMuted, "CSI-2 RX");
      stat_line("packets", d.packets, false);
      stat_line("frames", d.frames, false);
      stat_line("ECC fixed", d.ecc_corrected, false);
      stat_line("ECC bad", d.ecc_uncorrectable, true);
      stat_line("CRC errors", d.crc_errors, true);
      stat_line("other errors", d.errors() - d.ecc_uncorrectable - d.crc_errors,
                true);
      stat_line("lane errors", m_snap.rx.lane_errors, true);
      ImGui::TableNextColumn();
      ImGui::TextColored(kMuted, "AXI4-Stream");
      stat_line("frames in", a.frames_in, false);
      stat_line("frames out", a.frames_out, false);
      ImGui::TextColored(kMuted, "in stalled");
      ImGui::SameLine(ImGui::GetFontSize() * 9.5f);
      ImGui::Text("%.1f%%", pct(a.stall_in, a.stall_in + a.beats_in));
      ImGui::TextColored(kMuted, "out stalled");
      ImGui::SameLine(ImGui::GetFontSize() * 9.5f);
      ImGui::Text("%.1f%%", pct(a.stall_out, a.stall_out + a.beats_out));
      stat_line("protocol", m_snap.assembler.protocol_violations, true);
      stat_line("framing",
                m_snap.assembler.errors() -
                    m_snap.assembler.protocol_violations,
                true);
      stat_line("golden bad", m_snap.golden.mismatched, true);
      ImGui::EndTable();
    }
    ImGui::Spacing();
    ImGui::TextColored(kMuted,
                       "Space run/pause, Right step frame, '.' step cycle");
    ImGui::EndChild();
  }

  Board &m_board;
  ViewerOptions m_opts;
  Snapshot m_snap;
  Texture m_tex_source, m_tex_in, m_tex_out;
  std::vector<int> m_knob_req;
  float m_speed = 2e5f;
  int m_window = 160, m_scroll = 0;
};

bool save_screenshot(SDL_Renderer *r, const std::string &path) {
  const SdlPtr<SDL_Surface> s(SDL_RenderReadPixels(r, nullptr));
  return s && SDL_SaveBMP(s.get(), path.c_str());
}

void load_font(ImGuiIO &io, float scale) {
  const float size = 13.0f * scale;
  ImFontConfig cfg;
  cfg.OversampleH = 2;
  for (const char *path :
       {"/System/Library/Fonts/Menlo.ttc",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"}) {
    if (std::filesystem::exists(path) &&
        io.Fonts->AddFontFromFileTTF(path, size, &cfg)) {
      io.FontGlobalScale = 1.0f / scale;
      return;
    }
  }
  ImFontConfig def;
  def.SizePixels = size;
  io.Fonts->AddFontDefault(&def);
  io.FontGlobalScale = 1.0f / scale;
}

} // namespace

// ---- entry points -----------------------------------------------------------

int run(PipelineFactory make, const ViewerOptions &opts) {
  // Everything below is released in reverse order of declaration: the worker
  // thread joins first, then the UI's textures, ImGui, the renderer, the window
  // and SDL itself, whether run() returns or throws.
  const SdlSession sdl;
  if (!sdl) {
    std::fprintf(stderr, "csi2sim viewer: SDL_Init failed: %s\n",
                 SDL_GetError());
    return 2;
  }
  // Screenshot mode renders into a texture behind a hidden window: same
  // renderer path, nothing appears on screen (SDL's offscreen driver needs EGL,
  // absent on macOS).
  const bool shot = !opts.screenshot_path.empty();
  const SdlPtr<SDL_Window> window(
      SDL_CreateWindow(opts.title.c_str(), opts.width, opts.height,
                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                           (shot ? SDL_WINDOW_HIDDEN : 0)));
  const SdlPtr<SDL_Renderer> renderer(
      window ? SDL_CreateRenderer(window.get(), nullptr) : nullptr);
  if (!renderer) {
    std::fprintf(stderr, "csi2sim viewer: cannot create window: %s\n",
                 SDL_GetError());
    return 2;
  }
  SDL_SetRenderVSync(renderer.get(), shot ? 0 : 1);
  SdlPtr<SDL_Texture> target;
  if (shot) {
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window.get(), &pw, &ph);
    target.reset(SDL_CreateTexture(renderer.get(), SDL_PIXELFORMAT_RGBA32,
                                   SDL_TEXTUREACCESS_TARGET, pw, ph));
    if (!target) {
      std::fprintf(stderr, "csi2sim viewer: cannot create render target: %s\n",
                   SDL_GetError());
      return 2;
    }
  }

  const ImGuiSession imgui(window.get(), renderer.get());
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  ImGui::StyleColorsDark();
  ImGui::GetStyle().FrameRounding = 3;
  ImGui::GetStyle().ChildRounding = 4;
  float scale = SDL_GetWindowDisplayScale(window.get());
  if (!(scale >= 1.0f)) {
    scale = 1.0f;
  }
  load_font(io, scale);

  Board board;
  board.update_controls([&](Controls &c) {
    c.running = opts.start_running;
    c.cycles_per_second = opts.cycles_per_second;
  });
  Ui ui(board, opts);
  const Worker worker(board, std::move(make));

  int rc = 0;
  const auto t0 = Clock::now();
  int frames_after_ready = 0;
  bool quit = false;
  while (!quit) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      ImGui_ImplSDL3_ProcessEvent(&e);
      if (e.type == SDL_EVENT_QUIT ||
          (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
           e.window.windowID == SDL_GetWindowID(window.get()))) {
        quit = true;
      }
    }
    if (SDL_GetWindowFlags(window.get()) & SDL_WINDOW_MINIMIZED) {
      SDL_Delay(10);
      continue;
    }
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    ui.draw(renderer.get());
    ImGui::Render();
    if (target) {
      SDL_SetRenderTarget(renderer.get(), target.get());
    }
    SDL_SetRenderScale(renderer.get(), io.DisplayFramebufferScale.x,
                       io.DisplayFramebufferScale.y);
    SDL_SetRenderDrawColor(renderer.get(), 12, 12, 15, 255);
    SDL_RenderClear(renderer.get());
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer.get());

    if (shot) {
      const Snapshot &s = ui.snapshot();
      const bool ready = s.axis.frames_out >= opts.screenshot_after_frames ||
                         s.done || !s.error.empty();
      // A few frames after "ready" so the latest snapshot is on screen.
      if (ready && ++frames_after_ready > 3) {
        if (!save_screenshot(renderer.get(), opts.screenshot_path)) {
          std::fprintf(stderr, "screenshot failed: %s\n", SDL_GetError());
          rc = 2;
        } else {
          std::fprintf(stderr, "saved %s (%llu output frames, %llu errors)\n",
                       opts.screenshot_path.c_str(),
                       static_cast<unsigned long long>(s.axis.frames_out),
                       static_cast<unsigned long long>(s.errors()));
          if (s.errors() || !s.error.empty()) {
            rc = 1;
          }
        }
        quit = true;
      } else if (seconds_since(t0) > 300) {
        std::fprintf(stderr, "screenshot: timed out\n");
        rc = 2;
        quit = true;
      }
    }
    if (target) {
      SDL_SetRenderTarget(renderer.get(), nullptr);
    }
    SDL_RenderPresent(renderer.get());
    if (shot) {
      SDL_Delay(5); // no vsync to pace the loop
    }
  }
  return rc;
}

namespace {

constexpr const char *kViewerUsage = R"(usage: %s [video] [options]

  video                  any ffmpeg-readable file; omitted = scrolling colour bars
  --size WxH             frame size (default: clip size capped at 1280 wide; 640x360 for bars)
  --format F             yuv422 (default) | raw8 | raw10 | raw12 | rgb888
  --lanes N              CSI-2 data lanes, 1-4 (default 2)
  --frames N             frames per pass of the clip (default: all)
  --no-loop              play once instead of looping
  --queue N              RX frame queue depth before frames are dropped (default 2)
  --valid P              P(tvalid) of the source into the DUT (default 1)
  --ready P              P(tready) of the sink after the DUT (default 1)
  --out FILE             also write the DUT output (e.g. out.mp4)
  --speed C              start with a speed limit of C cycles/s
  --paused               start paused
  --headless N           no window: run N output frames, print checks, exit 1 on any error
  --screenshot FILE      run until --screenshot-after output frames, save the window, exit
  --screenshot-after N   (default 2)
)";

void parse_size(const std::string &s, uint32_t &w, uint32_t &h) {
  const auto x = s.find('x');
  if (x == std::string::npos) {
    throw Error("--size must be WxH, got '" + s + "'");
  }
  w = static_cast<uint32_t>(std::stoul(s.substr(0, x)));
  h = static_cast<uint32_t>(std::stoul(s.substr(x + 1)));
}

void print_checks(const Snapshot &s) {
  const auto u = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  std::printf("cycles %llu  frames: camera %llu, decoded %llu, "
              "into DUT %llu, out of DUT %llu, dropped %llu\n",
              u(s.cycle), u(s.link.frames_sent), u(s.link.frames_decoded),
              u(s.axis.frames_in), u(s.axis.frames_out),
              u(s.link.dropped_frames));
  std::printf("link: bursts %llu  lane_errors %llu   "
              "decoder: packets %llu  ecc_fixed %llu  errors %llu\n",
              u(s.link.bursts_sent), u(s.rx.lane_errors), u(s.decoder.packets),
              u(s.decoder.ecc_corrected), u(s.decoder.errors()));
  std::printf("axis: beats in %llu / out %llu  stalls in %llu / out %llu  "
              "assembler errors %llu\n",
              u(s.axis.beats_in), u(s.axis.beats_out), u(s.axis.stall_in),
              u(s.axis.stall_out), u(s.assembler.errors()));
  if (s.golden.enabled) {
    std::printf("golden: %llu checked, %llu mismatched\n", u(s.golden.checked),
                u(s.golden.mismatched));
  } else {
    std::printf("golden: no reference model\n");
  }
}

} // namespace

int run_cli(int argc, char **argv, const ConfiguredPipelineFactory &make,
            const std::string &title) {
  try {
    std::string video, out, size;
    PixelFormat format = PixelFormat::Yuv422_8;
    uint32_t frames = 0;
    uint64_t headless = 0;
    PipelineConfig cfg;
    ViewerOptions vo;
    vo.title = title;
    vo.screenshot_after_frames = 2;
    for (int i = 1; i < argc; ++i) {
      const std::string a = argv[i];
      auto value = [&]() -> std::string {
        if (i + 1 >= argc) {
          throw Error(a + " needs a value");
        }
        return argv[++i];
      };
      if (a == "-h" || a == "--help") {
        std::printf(kViewerUsage, argv[0]);
        return 0;
      } else if (a == "--size") {
        size = value();
      } else if (a == "--format") {
        format = parse_pixel_format(value());
      } else if (a == "--lanes") {
        cfg.link.lanes = static_cast<uint8_t>(std::stoul(value()));
      } else if (a == "--frames") {
        frames = static_cast<uint32_t>(std::stoul(value()));
      } else if (a == "--no-loop") {
        cfg.loop = false;
      } else if (a == "--queue") {
        cfg.rx_queue_frames = static_cast<uint32_t>(std::stoul(value()));
      } else if (a == "--valid") {
        cfg.axis_in.valid_probability = std::stod(value());
      } else if (a == "--ready") {
        cfg.axis_out.valid_probability = std::stod(value());
      } else if (a == "--out") {
        out = value();
      } else if (a == "--speed") {
        vo.cycles_per_second = std::stod(value());
      } else if (a == "--paused") {
        vo.start_running = false;
      } else if (a == "--headless") {
        headless = std::stoull(value());
      } else if (a == "--screenshot") {
        vo.screenshot_path = value();
      } else if (a == "--screenshot-after") {
        vo.screenshot_after_frames = std::stoull(value());
      } else if (!a.empty() && a[0] == '-') {
        throw Error("unknown option '" + a + "'");
      } else if (video.empty()) {
        video = a;
      } else {
        throw Error("unexpected argument '" + a + "'");
      }
    }
    cfg.link.validate();

    FrameFormat fmt{0, 0, format};
    if (!size.empty()) {
      parse_size(size, fmt.width, fmt.height);
    } else if (video.empty()) {
      fmt.width = 640;
      fmt.height = 360;
    } else {
      const io::VideoInfo info = io::probe_video(video);
      fmt.width = info.width;
      fmt.height = info.height;
      if (fmt.width > 1280) {
        fmt.height =
            static_cast<uint32_t>(std::lround(fmt.height * 1280.0 / fmt.width));
        fmt.width = 1280;
      }
      fmt.height &= ~1u;
      if (info.fps > 0) {
        cfg.output_fps = info.fps;
      }
    }
    const uint32_t m = width_multiple(fmt.format);
    fmt.width = fmt.width / m * m;
    fmt.validate();

    if (video.empty()) {
      // bars period
      const uint32_t n = frames ? frames : std::max(1u, fmt.width / 4);
      cfg.open_source = [fmt, n] {
        return std::make_unique<io::PatternSource>(fmt, io::Pattern::ColorBars,
                                                   n);
      };
    } else {
      cfg.open_source = [video, fmt, frames] {
        return std::make_unique<io::FfmpegSource>(
            video, fmt, io::FfmpegSourceOptions{.max_frames = frames});
      };
    }
    cfg.output_path = out;

    if (headless) {
      auto p = make(cfg);
      const uint64_t per_frame = 64ull * fmt.width * fmt.height + 100000;
      const HeadlessResult r =
          run_headless(*p, headless, headless * per_frame + 1000000);
      print_checks(r.snapshot);
      std::printf("%.2f s, %.2f M cycles/s\n", r.seconds,
                  r.snapshot.cycles_per_second / 1e6);
      const bool ok = !r.timed_out && r.snapshot.errors() == 0 &&
                      r.snapshot.axis.frames_out >= headless;
      std::printf("%s\n", ok ? "OK" : r.timed_out ? "TIMEOUT" : "ERRORS");
      return ok ? 0 : 1;
    }
    return run([make, cfg] { return make(cfg); }, vo);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "%s: %s\n\n", argv[0], e.what());
    std::fprintf(stderr, kViewerUsage, argv[0]);
    return 2;
  }
}

} // namespace csi2sim::viewer
