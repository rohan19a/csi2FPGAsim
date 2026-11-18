#include "csi2sim/io/frame_io.hpp"

#include "csi2sim/error.hpp"
#include "detail/subprocess.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <sstream>
#include <utility>

namespace csi2sim::io {

using detail::Subprocess;

// ---- PatternSource ----------------------------------------------------------

namespace {

struct Rgb {
  uint8_t r, g, b;
};

// 75% colour bars: white, yellow, cyan, green, magenta, red, blue, black.
constexpr std::array<Rgb, 8> kBars = {{{191, 191, 191},
                                       {191, 191, 0},
                                       {0, 191, 191},
                                       {0, 191, 0},
                                       {191, 0, 191},
                                       {191, 0, 0},
                                       {0, 0, 191},
                                       {0, 0, 0}}};

/// AXIS-packed pixel value for an RGB colour at column x in format f (BT.601
/// for YUV/luma).
uint32_t from_rgb(Rgb c, PixelFormat f, uint32_t x) {
  const int y = (66 * c.r + 129 * c.g + 25 * c.b + 128) / 256 + 16;
  switch (f) {
  case PixelFormat::Rgb888:
    return uint32_t{c.r} << 16 | uint32_t{c.b} << 8 | c.g;
  case PixelFormat::Yuv422_8: {
    const int u = (-38 * c.r - 74 * c.g + 112 * c.b + 128) / 256 + 128;
    const int v = (112 * c.r - 94 * c.g - 18 * c.b + 128) / 256 + 128;
    return static_cast<uint32_t>(((x & 1) ? v : u) << 8 | y);
  }
  default:
    return static_cast<uint32_t>(y) << (pixel_bits(f) - 8);
  }
}

} // namespace

PatternSource::PatternSource(FrameFormat fmt, Pattern p, uint32_t frames,
                             uint64_t seed)
    : m_fmt(fmt), m_pattern(p), m_frames(frames), m_rng(seed) {
  m_fmt.validate();
}

bool PatternSource::next(Frame &out) {
  if (m_index >= m_frames) {
    return false;
  }
  if (!(out.format() == m_fmt)) {
    out.reset(m_fmt);
  }
  const uint32_t f = m_index++;
  const auto mask =
      static_cast<uint32_t>((uint64_t{1} << pixel_bits(m_fmt.format)) - 1);

  for (uint32_t y = 0; y < m_fmt.height; ++y) {
    for (uint32_t x = 0; x < m_fmt.width; ++x) {
      uint32_t v = 0;
      switch (m_pattern) {
      case Pattern::ColorBars: {
        // colour bars scroll 4 px per frame
        const uint32_t bar = ((x + f * 4) % m_fmt.width) * 8 / m_fmt.width;
        v = from_rgb(kBars[bar], m_fmt.format, x);
        break;
      }
      case Pattern::Ramp:
        v = (x + 3 * y + 7 * f) * 0x00010101u;
        break;
      case Pattern::Checker:
        v = (((x + f) / 8 + y / 8) & 1) ? mask : 0;
        break;
      case Pattern::Random:
        v = static_cast<uint32_t>(m_rng.next());
        break;
      }
      out.set_pixel(x, y, v & mask);
    }
  }
  return true;
}

// ---- MemorySource -----------------------------------------------------------

MemorySource::MemorySource(std::vector<Frame> frames)
    : m_frames(std::move(frames)) {
  if (m_frames.empty()) {
    throw Error("MemorySource: no frames");
  }
  m_fmt = m_frames.front().format();
  for (const auto &f : m_frames) {
    if (!(f.format() == m_fmt)) {
      throw Error("MemorySource: frames have different formats");
    }
  }
}

bool MemorySource::next(Frame &out) {
  if (m_index >= m_frames.size()) {
    return false;
  }
  out = m_frames[m_index++];
  return true;
}

// ---- raw files --------------------------------------------------------------

RawFileSource::RawFileSource(const std::string &path, FrameFormat fmt,
                             uint32_t max_frames)
    : m_path(path), m_fmt(fmt), m_max_frames(max_frames) {
  m_fmt.validate();
  m_file.reset(std::fopen(path.c_str(), "rb"));
  if (!m_file) {
    throw Error("cannot open '" + path + "': " + std::strerror(errno));
  }
  std::setvbuf(m_file.get(), nullptr, _IOFBF, 1 << 20);
}

bool RawFileSource::next(Frame &out) {
  if (m_max_frames && m_count >= m_max_frames) {
    return false;
  }
  if (!(out.format() == m_fmt)) {
    out.reset(m_fmt);
  }
  const size_t n =
      std::fread(out.bytes().data(), 1, out.bytes().size(), m_file.get());
  if (n == 0) {
    return false;
  }
  if (n != out.bytes().size()) {
    throw Error("'" + m_path +
                "': partial frame at end of file (wrong size or format?)");
  }
  ++m_count;
  return true;
}

RawFileSink::RawFileSink(const std::string &path) : m_path(path) {
  m_file.reset(std::fopen(path.c_str(), "wb"));
  if (!m_file) {
    throw Error("cannot create '" + path + "': " + std::strerror(errno));
  }
}

void RawFileSink::write(const Frame &fr) {
  const auto bytes = fr.bytes();
  if (!m_file || std::fwrite(bytes.data(), 1, bytes.size(), m_file.get()) !=
                     bytes.size()) {
    throw Error("write to '" + m_path + "' failed");
  }
}

void RawFileSink::close() {
  if (m_file && std::fclose(m_file.release()) != 0) {
    throw Error("closing '" + m_path + "' failed");
  }
}

// ---- ffmpeg -----------------------------------------------------------------

VideoInfo probe_video(const std::string &path) {
  Subprocess p({"ffprobe", "-v", "error", "-select_streams", "v:0",
                "-show_entries", "stream=width,height,r_frame_rate", "-of",
                "csv=p=0", path},
               Subprocess::PipeTo::ChildStdout);
  const std::string out = p.read_all();
  p.wait_success("ffprobe '" + path + "'");

  VideoInfo info;
  char sep1 = 0, sep2 = 0;
  std::string rate;
  std::istringstream is(out);
  if (!(is >> info.width >> sep1 >> info.height >> sep2 >> rate) ||
      sep1 != ',' || sep2 != ',') {
    throw Error("ffprobe '" + path + "': unexpected output '" + out + "'");
  }
  const auto slash = rate.find('/');
  const double num = std::stod(rate.substr(0, slash));
  const double den =
      slash == std::string::npos ? 1.0 : std::stod(rate.substr(slash + 1));
  info.fps = den != 0 ? num / den : 0;
  return info;
}

FfmpegSource::FfmpegSource(const std::string &path, FrameFormat fmt,
                           const FfmpegSourceOptions &opts)
    : m_fmt(fmt) {
  if (m_fmt.width == 0 || m_fmt.height == 0) {
    const VideoInfo info = probe_video(path);
    if (m_fmt.width == 0) {
      m_fmt.width = info.width - info.width % width_multiple(m_fmt.format);
    }
    if (m_fmt.height == 0) {
      m_fmt.height = info.height;
    }
  }
  m_fmt.validate();

  std::string vf = "scale=" + std::to_string(m_fmt.width) + ":" +
                   std::to_string(m_fmt.height) + ":flags=area";
  if (!opts.extra_filters.empty()) {
    vf += "," + opts.extra_filters;
  }

  std::vector<std::string> args = {"ffmpeg", "-nostdin", "-hide_banner",
                                   "-loglevel", "error"};
  if (opts.start_seconds > 0) {
    args.insert(args.end(), {"-ss", std::to_string(opts.start_seconds)});
  }
  args.insert(args.end(), {"-i", path, "-an", "-vf", vf, "-pix_fmt",
                           std::string(ffmpeg_pix_fmt(m_fmt.format))});
  if (opts.max_frames) {
    args.insert(args.end(), {"-frames:v", std::to_string(opts.max_frames)});
  }
  args.insert(args.end(), {"-f", "rawvideo", "pipe:1"});

  m_proc = std::make_unique<Subprocess>(std::move(args),
                                        Subprocess::PipeTo::ChildStdout);
}

FfmpegSource::~FfmpegSource() = default;

bool FfmpegSource::next(Frame &out) {
  if (!m_proc) {
    return false;
  }
  if (!(out.format() == m_fmt)) {
    out.reset(m_fmt);
  }
  if (m_proc->read_exact(out.bytes().data(), out.bytes().size())) {
    return true;
  }
  auto p = std::move(m_proc);
  p->wait_success("ffmpeg decode");
  return false;
}

FfmpegSink::FfmpegSink(const std::string &path, FrameFormat fmt, double fps)
    : m_fmt(fmt) {
  m_fmt.validate();
  std::string ext = path.substr(path.find_last_of('.') == std::string::npos
                                    ? path.size()
                                    : path.find_last_of('.'));
  std::ranges::transform(ext, ext.begin(),
                         [](unsigned char c) { return std::tolower(c); });

  std::vector<std::string> args = {"ffmpeg",
                                   "-nostdin",
                                   "-hide_banner",
                                   "-loglevel",
                                   "error",
                                   "-y",
                                   "-f",
                                   "rawvideo",
                                   "-pix_fmt",
                                   std::string(ffmpeg_pix_fmt(m_fmt.format)),
                                   "-s",
                                   std::to_string(m_fmt.width) + "x" +
                                       std::to_string(m_fmt.height),
                                   "-r",
                                   std::to_string(fps),
                                   "-i",
                                   "pipe:0"};
  if (ext == ".mp4" || ext == ".mkv" || ext == ".mov") {
    args.insert(args.end(),
                {"-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "12"});
  }
  args.push_back(path);
  m_proc = std::make_unique<Subprocess>(std::move(args),
                                        Subprocess::PipeTo::ChildStdin);
}

FfmpegSink::~FfmpegSink() {
  // Destructors must not throw: a failed implicit close is reported, not
  // propagated. Call close() explicitly to get the exception.
  try {
    FfmpegSink::close();
  } catch (const std::exception &e) {
    std::fprintf(stderr, "csi2sim: FfmpegSink: %s\n", e.what());
  }
}

void FfmpegSink::write(const Frame &f) {
  if (!m_proc) {
    throw Error("FfmpegSink: write after close");
  }
  if (!(f.format() == m_fmt)) {
    throw Error("FfmpegSink: frame format differs from sink format");
  }
  m_proc->write_all(f.bytes().data(), f.bytes().size());
}

void FfmpegSink::close() {
  if (!m_proc) {
    return;
  }
  auto p = std::move(m_proc);
  p->wait_success("ffmpeg encode");
}

} // namespace csi2sim::io
