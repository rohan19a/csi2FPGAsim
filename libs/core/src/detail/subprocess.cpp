#include "detail/subprocess.hpp"

#include "csi2sim/error.hpp"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace csi2sim::detail {

namespace {
[[noreturn]] void fail(const std::string &what) {
  throw Error(what + ": " + std::strerror(errno));
}
} // namespace

Subprocess::Subprocess(std::vector<std::string> argv, PipeTo pipe_to) {
  for (const auto &a : argv) {
    m_cmdline += (m_cmdline.empty() ? "" : " ") + a;
  }

  int fds[2];
  if (::pipe(fds) != 0) {
    fail("pipe");
  }
  for (const int fd : fds) {
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
  }

  const bool to_stdout = pipe_to == PipeTo::ChildStdout;
  const int child_end = to_stdout ? fds[1] : fds[0];
  const int parent_end = to_stdout ? fds[0] : fds[1];

  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, child_end,
                                   to_stdout ? STDOUT_FILENO : STDIN_FILENO);

  std::vector<char *> cargv;
  cargv.reserve(argv.size() + 1);
  for (auto &a : argv) {
    cargv.push_back(a.data());
  }
  cargv.push_back(nullptr);

  const int rc =
      ::posix_spawnp(&m_pid, cargv[0], &fa, nullptr, cargv.data(), environ);
  posix_spawn_file_actions_destroy(&fa);
  ::close(child_end);
  if (rc != 0) {
    ::close(parent_end);
    errno = rc;
    fail("cannot start '" + argv[0] + "' (is it installed and on PATH?)");
  }
  m_fd = parent_end;
  m_child_writes = to_stdout;

  if (!to_stdout) {
#ifdef F_SETNOSIGPIPE
    ::fcntl(m_fd, F_SETNOSIGPIPE, 1);
#else
    std::signal(SIGPIPE, SIG_IGN); // DESIGN §5.3: process-wide fallback
#endif
  }
}

Subprocess::~Subprocess() {
  if (m_pid > 0 && m_status < 0) {
    // Abandoned mid-stream. A producer is SIGKILLed and reaped *before* its
    // pipe is closed, so it can never observe EPIPE and print errors (ffmpeg
    // treats SIGTERM as "finish gracefully", and kill() delivery is
    // asynchronous). A consumer gets EOF on its stdin by closing the pipe
    // first, then is reaped.
    if (m_child_writes) {
      ::kill(m_pid, SIGKILL);
    } else {
      close_pipe();
    }
    int st;
    while (::waitpid(m_pid, &st, 0) < 0 && errno == EINTR) {
    }
  }
  close_pipe();
}

void Subprocess::close_pipe() {
  if (m_fd >= 0) {
    ::close(m_fd);
  }
  m_fd = -1;
}

bool Subprocess::read_exact(void *buf, size_t n) {
  auto *p = static_cast<char *>(buf);
  size_t got = 0;
  while (got < n) {
    const ssize_t r = ::read(m_fd, p + got, n - got);
    if (r > 0) {
      got += static_cast<size_t>(r);
    } else if (r == 0) {
      if (got == 0) {
        return false;
      }
      throw Error("'" + m_cmdline + "': stream ended mid-frame (" +
                  std::to_string(got) + "/" + std::to_string(n) + " bytes)");
    } else if (errno != EINTR) {
      fail("read from '" + m_cmdline + "'");
    }
  }
  return true;
}

std::string Subprocess::read_all() {
  std::string s;
  char buf[4096];
  for (;;) {
    const ssize_t r = ::read(m_fd, buf, sizeof buf);
    if (r > 0) {
      s.append(buf, static_cast<size_t>(r));
    } else if (r == 0) {
      return s;
    } else if (errno != EINTR) {
      fail("read from '" + m_cmdline + "'");
    }
  }
}

void Subprocess::write_all(const void *buf, size_t n) {
  const auto *p = static_cast<const char *>(buf);
  while (n > 0) {
    const ssize_t w = ::write(m_fd, p, n);
    if (w > 0) {
      p += w;
      n -= static_cast<size_t>(w);
    } else if (w < 0 && errno != EINTR) {
      fail("write to '" + m_cmdline + "'");
    }
  }
}

int Subprocess::wait() {
  close_pipe();
  if (m_status >= 0 || m_pid <= 0) {
    return m_status;
  }
  int st = 0;
  while (::waitpid(m_pid, &st, 0) < 0) {
    if (errno != EINTR) {
      fail("waitpid");
    }
  }
  m_status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
  return m_status;
}

void Subprocess::wait_success(const std::string &what) {
  const int rc = wait();
  if (rc != 0) {
    throw Error(what + " failed (exit " + std::to_string(rc) +
                "): " + m_cmdline);
  }
}

} // namespace csi2sim::detail
