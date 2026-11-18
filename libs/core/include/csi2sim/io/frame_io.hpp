#ifndef CSI2SIM_IO_FRAME_IO_HPP
#define CSI2SIM_IO_FRAME_IO_HPP

#include "csi2sim/frame.hpp"
#include "csi2sim/rng.hpp"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace csi2sim::detail {
class Subprocess;

/// Lets std::unique_ptr own a C stream.
struct FileCloser {
  void operator()(std::FILE *f) const noexcept { std::fclose(f); }
};
using FilePtr = std::unique_ptr<std::FILE, FileCloser>;
} // namespace csi2sim::detail

namespace csi2sim::io {

/// Pull-model frame producer. next() reuses `out`'s buffer when the format
/// matches.
class FrameSource {
public:
  virtual ~FrameSource() = default;
  virtual const FrameFormat &format() const = 0;
  virtual bool next(Frame &out) = 0; ///< false = exhausted
};

class FrameSink {
public:
  virtual ~FrameSink() = default;
  virtual void write(const Frame &) = 0;
  /// flush / wait for subprocess (destructors call it too)
  virtual void close() {}
};

// ---- synthetic --------------------------------------------------------------

enum class Pattern : uint8_t { ColorBars, Ramp, Checker, Random };

/// Deterministic test patterns; content changes from frame to frame.
class PatternSource : public FrameSource {
public:
  PatternSource(FrameFormat fmt, Pattern p, uint32_t frames, uint64_t seed = 1);
  const FrameFormat &format() const override { return m_fmt; }
  bool next(Frame &out) override;

private:
  FrameFormat m_fmt;
  Pattern m_pattern;
  uint32_t m_frames, m_index = 0;
  Rng m_rng;
};

class MemorySource : public FrameSource {
public:
  /// all frames must share one format
  explicit MemorySource(std::vector<Frame> frames);
  const FrameFormat &format() const override { return m_fmt; }
  bool next(Frame &out) override;

private:
  std::vector<Frame> m_frames;
  FrameFormat m_fmt;
  size_t m_index = 0;
};

class MemorySink : public FrameSink {
public:
  void write(const Frame &f) override { frames.push_back(f); }
  std::vector<Frame> frames;
};

// ---- raw files --------------------------------------------------------------

/// Headerless file of back-to-back frames in the format's storage layout (e.g.
/// a .yuv written by `ffmpeg -pix_fmt uyvy422 -f rawvideo`).
class RawFileSource : public FrameSource {
public:
  RawFileSource(const std::string &path, FrameFormat fmt,
                uint32_t max_frames = 0);
  const FrameFormat &format() const override { return m_fmt; }
  bool next(Frame &out) override;

private:
  detail::FilePtr m_file;
  std::string m_path;
  FrameFormat m_fmt;
  uint32_t m_max_frames, m_count = 0;
};

class RawFileSink : public FrameSink {
public:
  explicit RawFileSink(const std::string &path);
  void write(const Frame &) override;
  void close() override;

private:
  detail::FilePtr m_file;
  std::string m_path;
};

// ---- ffmpeg -----------------------------------------------------------------

struct VideoInfo {
  uint32_t width = 0, height = 0;
  double fps = 0;
};

/// Query a video file's first video stream with ffprobe. Throws on failure.
VideoInfo probe_video(const std::string &path);

struct FfmpegSourceOptions {
  uint32_t max_frames = 0;   ///< 0 = whole clip
  double start_seconds = 0;  ///< seek before decoding
  std::string extra_filters; ///< appended to the -vf chain, e.g. "hflip"
};

/// Decodes any ffmpeg-readable file to `fmt` (scaled with area averaging). If
/// fmt's width/height are 0 the native size is used (rounded down to the width
/// multiple).
class FfmpegSource : public FrameSource {
public:
  FfmpegSource(const std::string &path, FrameFormat fmt,
               const FfmpegSourceOptions &opts = {});
  ~FfmpegSource() override;
  const FrameFormat &format() const override { return m_fmt; }
  bool next(Frame &out) override;

private:
  FrameFormat m_fmt;
  std::unique_ptr<detail::Subprocess> m_proc;
};

/// Encodes frames with ffmpeg. .mp4/.mkv/.mov -> H.264 yuv420p; a path
/// containing '%' (e.g. "out_%04d.png") -> image sequence; anything else ->
/// ffmpeg's choice by extension.
class FfmpegSink : public FrameSink {
public:
  FfmpegSink(const std::string &path, FrameFormat fmt, double fps = 30);
  ~FfmpegSink() override;
  void write(const Frame &) override;
  void close() override;

private:
  FrameFormat m_fmt;
  std::unique_ptr<detail::Subprocess> m_proc;
};

} // namespace csi2sim::io

#endif // CSI2SIM_IO_FRAME_IO_HPP
