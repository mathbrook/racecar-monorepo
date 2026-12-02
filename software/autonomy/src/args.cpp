#include <csignal>
#include <stdexcept>

#include "ksu_autonomy/app.hpp"

namespace ksu_autonomy {

std::atomic<bool> g_stop{false};

Args::Args(int argc, char** argv, const std::set<std::string>& options,
           const std::set<std::string>& switches) {
  for (int i = 1; i < argc; ++i) {
    std::string arg = argv[i];
    if (arg.rfind("--", 0) != 0) {
      positional_.push_back(arg);
      continue;
    }
    auto name = arg.substr(2);
    if (switches.count(name)) {
      values_[name].push_back("");
    } else if (options.count(name)) {
      if (i + 1 >= argc) {
        throw std::invalid_argument(arg + " needs a value");
      }
      values_[name].push_back(argv[++i]);
    } else {
      throw std::invalid_argument("unknown option " + arg);
    }
  }
}

std::string Args::get(const std::string& name, const std::string& fallback) const {
  auto it = values_.find(name);
  return it == values_.end() ? fallback : it->second.back();
}

double Args::get_number(const std::string& name, double fallback) const {
  if (!has(name)) {
    return fallback;
  }
  auto text = get(name);
  try {
    size_t used = 0;
    double value = std::stod(text, &used);
    if (used == text.size()) {
      return value;
    }
  } catch (const std::exception&) {
  }
  throw std::invalid_argument("--" + name + " takes a number, not " + text);
}

const std::vector<std::string>& Args::all(const std::string& name) const {
  static const std::vector<std::string> none;
  auto it = values_.find(name);
  return it == values_.end() ? none : it->second;
}

void install_stop_handlers() {
  auto on_signal = [](int) { g_stop = true; };
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);
}

}  // namespace ksu_autonomy
