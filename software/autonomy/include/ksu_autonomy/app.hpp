#pragma once

// What the stack's programs share: their command lines, and stopping on Ctrl-C.

#include <atomic>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace ksu_autonomy {

// --name VALUE options (each may repeat), --name switches, and positional arguments.
class Args {
 public:
  // Throws std::invalid_argument on an unknown option or a missing value.
  Args(int argc, char** argv, const std::set<std::string>& options, const std::set<std::string>& switches);

  bool has(const std::string& name) const { return values_.count(name) > 0; }
  // The last value given, or the fallback
  std::string get(const std::string& name, const std::string& fallback = "") const;
  double get_number(const std::string& name, double fallback) const;  // throws std::invalid_argument
  const std::vector<std::string>& all(const std::string& name) const;
  const std::vector<std::string>& positional() const { return positional_; }

 private:
  std::map<std::string, std::vector<std::string>> values_;
  std::vector<std::string> positional_;
};

// Set by SIGINT and SIGTERM once install_stop_handlers() has run.
extern std::atomic<bool> g_stop;
void install_stop_handlers();

}  // namespace ksu_autonomy
