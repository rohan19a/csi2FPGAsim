#ifndef CSI2SIM_DETAIL_SUBPROCESS_HPP
#define CSI2SIM_DETAIL_SUBPROCESS_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

namespace csi2sim::detail {

/// A child process with one pipe to its stdin or stdout. Spawned with
/// posix_spawnp (no shell). stderr is inherited so ffmpeg errors show up in the
/// test log.
class Subprocess {
public:
  enum class PipeTo : uint8_t { ChildStdout, ChildStdin };

  Subprocess(std::vector<std::string> argv, PipeTo pipe);
  /// closes the pipe and reaps the child (kills it if still reading)
  ~Subprocess();
  Subprocess(const Subprocess &) = delete;
  Subprocess &operator=(const Subprocess &) = delete;

  /// Read exactly n bytes. Returns false on EOF before the first byte; throws
  /// on a partial read.
  bool read_exact(void *buf, size_t n);
  /// Read until EOF.
  std::string read_all();
  /// Write all bytes; throws if the child has gone away.
  void write_all(const void *buf, size_t n);

  /// Close the pipe and wait. Returns the exit code (128+signal if killed).
  int wait();
  /// wait() and throw Error("<what> failed ...") on non-zero exit.
  void wait_success(const std::string &what);

  const std::string &command_line() const { return m_cmdline; }

private:
  void close_pipe();
  pid_t m_pid = -1;
  int m_fd = -1;
  int m_status = -1;
  bool m_child_writes = false;
  std::string m_cmdline;
};

} // namespace csi2sim::detail

#endif // CSI2SIM_DETAIL_SUBPROCESS_HPP
