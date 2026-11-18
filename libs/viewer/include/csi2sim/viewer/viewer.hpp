#ifndef CSI2SIM_VIEWER_VIEWER_HPP
#define CSI2SIM_VIEWER_VIEWER_HPP

// Live GUI for a viewer::Pipeline (DESIGN §15). Library csi2sim_viewer: SDL3 +
// Dear ImGui. No Verilator dependency: the DUT-specific pipeline arrives
// through a factory.

#include "csi2sim/viewer/pipeline.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace csi2sim::viewer {

struct ViewerOptions {
  std::string title = "csi2sim viewer";
  int width = 1600, height = 1000; ///< initial window size (points)
  double cycles_per_second = 0;    ///< initial speed limit; 0 = unlimited
  bool start_running = true;
  std::string screenshot_path; ///< if set: save the window as BMP and exit
  /// take the screenshot once this many output frames exist
  uint64_t screenshot_after_frames = 1;
};

/// Open the window and run until it is closed. The factory is called on the
/// worker thread (and again on Restart). Returns a process exit code.
int run(PipelineFactory make, const ViewerOptions &opts);

using ConfiguredPipelineFactory =
    std::function<std::unique_ptr<Pipeline>(const PipelineConfig &)>;

/// Complete main() for a viewer executable (DESIGN §15.6): parses the command
/// line into a PipelineConfig and ViewerOptions, then runs headless or with the
/// window.
int run_cli(int argc, char **argv, const ConfiguredPipelineFactory &make,
            const std::string &title);

} // namespace csi2sim::viewer

#endif // CSI2SIM_VIEWER_VIEWER_HPP
