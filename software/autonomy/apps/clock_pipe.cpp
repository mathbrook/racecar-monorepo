// ksu_autonomy_clock_pipe: a program that doesn't speak Zenoh (the VCU's SIL) as a member of the
// sim's clock in lockstep (lockstep.hpp, sim/AUTONOMY.md "The clock"). Runs the program with two
// pipes, fd 3 its ticks in and fd 4 its acks out, one line each, in the clock's own words:
//
//   the program, once its CAN sockets are open:  "ready"
//   to it, each tick it's due at:                "STEP T_NS IF=N ..."     (the tick)
//   from it, when it's done the step:            "STEP NEXT_NS IF=N ..."  (its ack)
//
// and joins the clock as NAME once it's ready. It goes when the program does (and takes it along).
#include <fcntl.h>
#include <signal.h>
#include <spdlog/spdlog.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "ksu_autonomy/app.hpp"
#include "ksu_autonomy/lockstep.hpp"
#include "ksu_autonomy/transport.hpp"

namespace {

constexpr const char* kUsage =
    R"(Usage: ksu_autonomy_clock_pipe --clock NAME [--run NAME] [--connect LOC] [--listen LOC] [--no-scout]
                                -- PROGRAM [ARGS...]

  --clock NAME   the member's name on the sim's clock
  PROGRAM gets its ticks on fd 3 and answers on fd 4, a line each (vcu-sil: --clock-fds 3 4)
)";

// A line from the program, without its newline; nothing at its end
std::optional<std::string> read_line(FILE* in) {
  char* line = nullptr;
  size_t size = 0;
  ssize_t n = -1;
  do {
    errno = 0;
    n = getline(&line, &size, in);
  } while (n < 0 && errno == EINTR && !ksu_autonomy::g_stop && (clearerr(in), true));
  std::optional<std::string> out;
  if (n >= 0) {
    out.emplace(line, size_t(n));
    while (!out->empty() && (out->back() == '\n' || out->back() == '\r')) out->pop_back();
  }
  free(line);
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  using namespace ksu_autonomy;
  int split = 1;
  while (split < argc && std::string(argv[split]) != "--") ++split;
  std::string name;
  SessionOptions options;
  try {
    Args args(split, argv, {"clock"}, {"help"});
    if (args.has("help")) {
      std::cerr << kUsage << kSessionUsage;
      return 0;
    }
    options = session_options(args);
    name = args.get("clock");
    if (name.empty() || split + 1 >= argc || !args.positional().empty()) {
      throw std::invalid_argument("needs --clock NAME and -- PROGRAM");
    }
  } catch (const std::invalid_argument& e) {
    std::cerr << e.what() << "\n" << kUsage << kSessionUsage;
    return 1;
  }
  options.lossless = true;

  int to_child[2], from_child[2];
  if (pipe(to_child) != 0 || pipe(from_child) != 0) {
    spdlog::critical("pipe: {}", std::strerror(errno));
    return 1;
  }
  const pid_t child = fork();
  if (child < 0) {
    spdlog::critical("fork: {}", std::strerror(errno));
    return 1;
  }
  if (child == 0) {
    prctl(PR_SET_PDEATHSIG, SIGTERM);  // if this goes, so does it
    // Out of the way of 3 and 4 first, then onto them
    const int in = fcntl(to_child[0], F_DUPFD, 10), out = fcntl(from_child[1], F_DUPFD, 10);
    dup2(in, 3);
    dup2(out, 4);
    for (const int fd : {to_child[0], to_child[1], from_child[0], from_child[1], in, out}) {
      if (fd != 3 && fd != 4) close(fd);
    }
    execvp(argv[split + 1], argv + split + 1);
    std::fprintf(stderr, "ksu_autonomy_clock_pipe: %s: %s\n", argv[split + 1], std::strerror(errno));
    _exit(127);
  }
  close(to_child[0]);
  close(from_child[1]);
  FILE* ticks = fdopen(to_child[1], "w");
  FILE* acks = fdopen(from_child[0], "r");
  signal(SIGPIPE, SIG_IGN);

  install_stop_handlers();
  // ...without SA_RESTART, so a stop interrupts a read from a program that's hung
  struct sigaction stop_action{};
  stop_action.sa_handler = [](int) { g_stop = true; };
  sigaction(SIGINT, &stop_action, nullptr);
  sigaction(SIGTERM, &stop_action, nullptr);
  int status = 0;
  const auto finish = [&](int code) {
    std::fclose(ticks);  // its end of the clock: it stops waiting for a tick
    kill(child, SIGTERM);
    waitpid(child, &status, 0);
    return code;
  };
  try {
    Session session(options);
    lockstep::Member member(session, name);
    const auto ready = read_line(acks);
    if (!ready || *ready != "ready") {
      spdlog::critical("{} didn't say it was ready", argv[split + 1]);
      return finish(1);
    }
    member.join();
    spdlog::info("{} on the sim's clock under {}, as {}", argv[split + 1], session.prefix(), name);
    while (!g_stop) {
      const auto tick = member.next(std::chrono::milliseconds(100));
      if (!tick) {
        if (waitpid(child, &status, WNOHANG) == child) {
          spdlog::error("{} exited", argv[split + 1]);
          std::fclose(ticks);
          return 1;
        }
        continue;
      }
      std::fprintf(ticks, "%s\n", lockstep::encode(*tick).c_str());
      std::fflush(ticks);
      const auto line = read_line(acks);
      const auto ack = line ? lockstep::decode_ack(*line) : std::nullopt;
      if (!ack || ack->step != tick->step) {
        if (!g_stop) {
          spdlog::error("{}: {}", argv[split + 1],
                        line ? "an ack this doesn't read: \"" + *line + "\"" : "gone");
        }
        return finish(1);
      }
      member.ack(*tick, ack->next_ns, ack->sent);
    }
  } catch (const std::exception& e) {
    spdlog::critical("--clock {}: {}", name, e.what());
    return finish(1);
  }
  return finish(0);
}
