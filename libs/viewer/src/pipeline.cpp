#include "csi2sim/viewer/pipeline.hpp"

#include "csi2sim/error.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <utility>

namespace csi2sim::viewer {

RepeatSource::RepeatSource(SourceFactory open, bool loop)
    : m_open(std::move(open)), m_src(m_open()), m_loop(loop) {
  if (!m_src) {
    throw Error("RepeatSource: factory returned no source");
  }
}

bool RepeatSource::next(Frame &out) {
  if (m_src->next(out)) {
    ++m_frames;
    ++m_frames_this_pass;
    return true;
  }
  if (!m_loop || m_frames_this_pass == 0) {
    return false;
  }
  const FrameFormat fmt = m_src->format();
  m_src.reset(); // close the old one first (an ffmpeg subprocess)
  m_src = m_open();
  if (!m_src || !(m_src->format() == fmt)) {
    throw Error("RepeatSource: re-opened source has a different format");
  }
  ++m_loops;
  m_frames_this_pass = 0;
  if (!m_src->next(out)) {
    return false;
  }
  ++m_frames;
  ++m_frames_this_pass;
  return true;
}

PacketInfo inspect_packet(std::span<const uint8_t> b, uint64_t cycle) {
  using namespace csi2;
  PacketInfo p;
  p.cycle = cycle;
  p.bytes = static_cast<uint32_t>(b.size());
  if (b.size() < kHeaderBytes) {
    p.truncated = true;
    return p;
  }
  const HeaderDecode hd = read_header(b.data());
  p.header = hd.header;
  p.ecc = hd.ecc;
  if (hd.ecc == EccResult::Uncorrectable) {
    return p;
  }
  p.long_packet = !is_short(p.header.dt);
  if (!p.long_packet) {
    return p;
  }
  const size_t wc = p.header.wc;
  if (b.size() < kHeaderBytes + wc + kFooterBytes) {
    p.truncated = true;
    p.crc_ok = false;
    return p;
  }
  const uint8_t *crc_bytes = b.data() + kHeaderBytes + wc;
  const auto crc = static_cast<uint16_t>(crc_bytes[0] | crc_bytes[1] << 8);
  p.crc_ok = crc16(b.subspan(kHeaderBytes, wc)) == crc;
  return p;
}

std::string data_type_name(csi2::DataType dt) {
  using csi2::DataType;
  switch (dt) {
  case DataType::FrameStart:
    return "FS";
  case DataType::FrameEnd:
    return "FE";
  case DataType::LineStart:
    return "LS";
  case DataType::LineEnd:
    return "LE";
  case DataType::Yuv422_8:
    return "YUV422_8";
  case DataType::Rgb888:
    return "RGB888";
  case DataType::Raw8:
    return "RAW8";
  case DataType::Raw10:
    return "RAW10";
  case DataType::Raw12:
    return "RAW12";
  }
  std::array<char, 8> buf{};
  std::snprintf(buf.data(), buf.size(), "0x%02X", static_cast<unsigned>(dt));
  return buf.data();
}

} // namespace csi2sim::viewer

namespace csi2sim::viewer {

HeadlessResult run_headless(Pipeline &p, uint64_t frames, uint64_t max_cycles) {
  using Clock = std::chrono::steady_clock;
  HeadlessResult r;
  const auto t0 = Clock::now();
  uint64_t cycles = 0;
  while (p.output_frames() < frames && !p.done() && cycles < max_cycles) {
    cycles += p.run(std::min<uint64_t>(1u << 20, max_cycles - cycles),
                    /*stop_on_frame=*/true);
  }
  r.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
  r.timed_out = p.output_frames() < frames && !p.done();
  p.publish(r.snapshot);
  r.snapshot.cycles_per_second =
      r.seconds > 0 ? static_cast<double>(cycles) / r.seconds : 0;
  return r;
}

} // namespace csi2sim::viewer
