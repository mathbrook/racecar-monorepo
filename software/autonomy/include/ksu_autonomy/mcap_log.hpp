#pragma once

// Recording the stack's messages to MCAP, and reading them back for replay. Each topic is a
// channel; each type a protobuf schema (its file and the files it imports), so Foxglove and
// the mcap CLI read the recording without this code.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>

#include "ksu_autonomy/transport.hpp"

namespace mcap {
class McapWriter;
}

namespace ksu_autonomy {

class McapRecorder {
 public:
  // Opens the file (replacing it); metadata goes in its "ksu_autonomy" metadata record.
  // Throws std::runtime_error if it can't.
  McapRecorder(const std::filesystem::path& path, const std::map<std::string, std::string>& metadata = {});
  ~McapRecorder();
  McapRecorder(const McapRecorder&) = delete;
  McapRecorder& operator=(const McapRecorder&) = delete;

  // False, and nothing written, if this build doesn't know the envelope's type: without its
  // schema the bytes couldn't be read again.
  bool write(const Envelope& envelope, uint64_t log_ns);

  // Ends the file. The destructor does it too.
  void close();

  uint64_t written() const { return written_; }

 private:
  std::unique_ptr<mcap::McapWriter> writer_;
  std::map<std::string, uint16_t> schema_of_type_;
  std::map<std::string, uint16_t> channel_of_topic_;
  std::map<uint16_t, uint32_t> sequence_of_channel_;
  uint64_t written_ = 0;
  bool open_ = false;
};

struct RecordedMessage {
  Envelope envelope;
  uint64_t log_ns;
};

// Every message in the file, in log time order; stops early if the callback returns false.
// The types needn't be ones this build knows: the bytes go through as they are. Throws
// std::runtime_error if the file can't be read.
void read_mcap(const std::filesystem::path& path,
               const std::function<bool(const RecordedMessage&)>& callback);

}  // namespace ksu_autonomy
