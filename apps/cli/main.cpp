// csi2sim command line tool (DESIGN §11).

#include "csi2sim/csi2sim.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

using namespace csi2sim;

namespace {

constexpr const char *kUsage = R"(usage:
  csi2sim encode -i <video|raw> -o <out.csi2> --format <fmt> [--size WxH] [--frames N]
                 [--raw] [--line-sync] [--vc N] [--hex --lanes N]
  csi2sim decode -i <in.csi2> -o <out> --format <fmt> --size WxH [--vc N]
  csi2sim probe  -i <video>

  <fmt>        raw8 | raw10 | raw12 | rgb888 | yuv422
  --size       required for --raw input and for decode; default for video = native size
  --raw        input is a headerless raw frame file in the format's storage layout
  --line-sync  emit LS/LE packets
  --hex        write per-cycle PPI lane words for $readmemh instead of a packet file.
               Each line is one cycle: {sync[N], active[N], valid[N], data[8N]} (MSB..LSB)
  decode -o    .mp4/.mkv/.mov/.png/... via ffmpeg; .raw/.yuv/.bin as raw frames; '-' = none
)";

struct Args {
  std::string cmd;
  std::map<std::string, std::string> opt;
  bool has(const std::string &k) const { return opt.count(k) != 0; }
  std::string get(const std::string &k, const std::string &def = "") const {
    auto it = opt.find(k);
    return it == opt.end() ? def : it->second;
  }
  std::string need(const std::string &k) const {
    if (!has(k)) {
      throw Error("missing " + k);
    }
    return opt.at(k);
  }
};

Args parse(int argc, char **argv) {
  if (argc < 2) {
    throw Error("no command");
  }
  Args a;
  a.cmd = argv[1];
  constexpr std::array<std::string_view, 3> kFlags = {"--raw", "--line-sync",
                                                      "--hex"};
  for (int i = 2; i < argc; ++i) {
    const std::string k = argv[i];
    if (!k.starts_with("-")) {
      throw Error("unexpected argument '" + k + "'");
    }
    if (std::ranges::find(kFlags, k) != kFlags.end()) {
      a.opt[k] = "1";
    } else {
      if (i + 1 >= argc) {
        throw Error(k + " needs a value");
      }
      a.opt[k] = argv[++i];
    }
  }
  return a;
}

void parse_size(const std::string &s, FrameFormat &fmt) {
  const auto x = s.find('x');
  if (x == std::string::npos) {
    throw Error("--size must be WxH, got '" + s + "'");
  }
  fmt.width = static_cast<uint32_t>(std::stoul(s.substr(0, x)));
  fmt.height = static_cast<uint32_t>(std::stoul(s.substr(x + 1)));
}

bool is_raw_ext(const std::string &path) {
  for (const char *e : {".raw", ".yuv", ".bin"}) {
    const size_t n = std::strlen(e);
    if (path.size() >= n && path.compare(path.size() - n, n, e) == 0) {
      return true;
    }
  }
  return false;
}

int cmd_probe(const Args &a) {
  const auto info = io::probe_video(a.need("-i"));
  std::printf("%ux%u @ %.3f fps\n", info.width, info.height, info.fps);
  return 0;
}

int cmd_encode(const Args &a) {
  FrameFormat fmt;
  fmt.format = parse_pixel_format(a.need("--format"));
  if (a.has("--size")) {
    parse_size(a.get("--size"), fmt);
  }
  const uint32_t frames =
      static_cast<uint32_t>(std::stoul(a.get("--frames", "0")));
  const std::string in = a.need("-i"), out = a.need("-o");

  std::unique_ptr<io::FrameSource> src;
  if (a.has("--raw")) {
    if (!a.has("--size")) {
      throw Error("--raw input needs --size");
    }
    src = std::make_unique<io::RawFileSource>(in, fmt, frames);
  } else {
    src = std::make_unique<io::FfmpegSource>(
        in, fmt, io::FfmpegSourceOptions{.max_frames = frames});
  }
  const FrameFormat &f = src->format();

  csi2::Encoder enc({.vc = static_cast<uint8_t>(std::stoul(a.get("--vc", "0"))),
                     .line_sync_packets = a.has("--line-sync")});
  std::ofstream os(out, std::ios::binary);
  if (!os) {
    throw Error("cannot create '" + out + "'");
  }

  uint64_t n_frames = 0, n_units = 0;
  if (a.has("--hex")) {
    const auto lanes = static_cast<uint8_t>(std::stoul(a.get("--lanes", "2")));
    phy::PpiTransmitter tx(
        *src, enc,
        {.lanes = lanes, .lp_gap_cycles = 4, .frame_gap_cycles = 64});
    const int digits = (8 * lanes + 3 * lanes + 3) / 4;
    char line[32];
    while (!tx.done()) {
      const phy::PpiCycle c = tx.next();
      const uint64_t w = uint64_t{c.data} | uint64_t{c.valid} << (8 * lanes) |
                         uint64_t{c.active} << (9 * lanes) |
                         uint64_t{c.sync} << (10 * lanes);
      std::snprintf(line, sizeof line, "%0*llx\n", digits,
                    static_cast<unsigned long long>(w));
      os << line;
      ++n_units;
    }
    n_frames = tx.frames_sent();
    std::fprintf(stderr,
                 "%s: %llu frames %ux%u %s -> %llu cycles (%u lanes, hex)\n",
                 out.c_str(), static_cast<unsigned long long>(n_frames),
                 f.width, f.height, std::string(to_string(f.format)).c_str(),
                 static_cast<unsigned long long>(n_units), lanes);
  } else {
    Frame fr;
    csi2::EncodedFrame ef;
    while (src->next(fr)) {
      enc.encode(fr, ef);
      os.write(reinterpret_cast<const char *>(ef.bytes.data()),
               static_cast<std::streamsize>(ef.bytes.size()));
      n_units += ef.bytes.size();
      ++n_frames;
    }
    std::fprintf(stderr, "%s: %llu frames %ux%u %s -> %llu bytes\n",
                 out.c_str(), static_cast<unsigned long long>(n_frames),
                 f.width, f.height, std::string(to_string(f.format)).c_str(),
                 static_cast<unsigned long long>(n_units));
  }
  if (!os.flush()) {
    throw Error("write to '" + out + "' failed");
  }
  return 0;
}

int cmd_decode(const Args &a) {
  FrameFormat fmt;
  fmt.format = parse_pixel_format(a.need("--format"));
  parse_size(a.need("--size"), fmt);
  fmt.validate();
  const std::string in = a.need("-i"), out = a.get("-o", "-");

  std::ifstream is(in, std::ios::binary);
  if (!is) {
    throw Error("cannot open '" + in + "'");
  }
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(is)),
                                   std::istreambuf_iterator<char>());

  csi2::Decoder dec(fmt, static_cast<uint8_t>(std::stoul(a.get("--vc", "0"))));
  // a packet file is one long burst of back-to-back packets
  dec.push_burst(bytes);

  std::unique_ptr<io::FrameSink> sink;
  if (out != "-") {
    if (is_raw_ext(out)) {
      sink = std::make_unique<io::RawFileSink>(out);
    } else {
      sink = std::make_unique<io::FfmpegSink>(out, fmt);
    }
  }
  Frame f;
  while (dec.pop_frame(f)) {
    if (sink) {
      sink->write(f);
    }
  }
  if (sink) {
    sink->close();
  }

  const auto &s = dec.stats();
  std::printf("packets %llu  frames %llu  lines %llu\n",
              static_cast<unsigned long long>(s.packets),
              static_cast<unsigned long long>(s.frames),
              static_cast<unsigned long long>(s.lines));
  std::printf("ecc_corrected %llu  ecc_uncorrectable %llu  crc %llu  "
              "truncated %llu  word_count %llu\n",
              static_cast<unsigned long long>(s.ecc_corrected),
              static_cast<unsigned long long>(s.ecc_uncorrectable),
              static_cast<unsigned long long>(s.crc_errors),
              static_cast<unsigned long long>(s.truncated_packets),
              static_cast<unsigned long long>(s.word_count_errors));
  std::printf("data_type %llu  line_count %llu  fs_without_fe %llu  "
              "fe_without_fs %llu  frame_number %llu\n",
              static_cast<unsigned long long>(s.unexpected_data_type),
              static_cast<unsigned long long>(s.line_count_errors),
              static_cast<unsigned long long>(s.fs_without_fe),
              static_cast<unsigned long long>(s.fe_without_fs),
              static_cast<unsigned long long>(s.frame_number_errors));
  std::printf("%s\n", s.errors() == 0 ? "OK" : "ERRORS");
  return s.errors() == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char **argv) {
  try {
    const Args a = parse(argc, argv);
    if (a.cmd == "encode") {
      return cmd_encode(a);
    }
    if (a.cmd == "decode") {
      return cmd_decode(a);
    }
    if (a.cmd == "probe") {
      return cmd_probe(a);
    }
    if (a.cmd == "-h" || a.cmd == "--help" || a.cmd == "help") {
      std::fputs(kUsage, stdout);
      return 0;
    }
    throw Error("unknown command '" + a.cmd + "'");
  } catch (const std::exception &e) {
    std::fprintf(stderr, "csi2sim: %s\n\n%s", e.what(), kUsage);
    return 2;
  }
}
