#define MCAP_IMPLEMENTATION
#include "ksu_autonomy/mcap_log.hpp"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/descriptor.pb.h>

#include <algorithm>
#include <mcap/mcap.hpp>
#include <set>
#include <stdexcept>

#ifndef KSU_AUTONOMY_REV
#define KSU_AUTONOMY_REV "unknown"
#endif

namespace ksu_autonomy {

namespace {

// A file and everything it imports, imports first, each once
void add_file(const google::protobuf::FileDescriptor* file, std::set<std::string>& seen,
              google::protobuf::FileDescriptorSet& set) {
  if (!seen.insert(std::string(file->name())).second) {
    return;
  }
  for (int i = 0; i < file->dependency_count(); ++i) {
    add_file(file->dependency(i), seen, set);
  }
  file->CopyTo(set.add_file());
}

}  // namespace

McapRecorder::McapRecorder(const std::filesystem::path& path,
                           const std::map<std::string, std::string>& metadata)
    : writer_(std::make_unique<mcap::McapWriter>()) {
  mcap::McapWriterOptions options("");
  options.compression = mcap::Compression::Zstd;
  auto status = writer_->open(path.string(), options);
  if (!status.ok()) {
    throw std::runtime_error("can't write " + path.string() + ": " + status.message);
  }
  open_ = true;
  mcap::Metadata record;
  record.name = "ksu_autonomy";
  record.metadata = {metadata.begin(), metadata.end()};
  record.metadata.emplace("revision", KSU_AUTONOMY_REV);
  (void)writer_->write(record);
}

McapRecorder::~McapRecorder() { close(); }

void McapRecorder::close() {
  if (open_) {
    writer_->close();
    open_ = false;
  }
}

bool McapRecorder::write(const Envelope& envelope, uint64_t log_ns) {
  auto schema = schema_of_type_.find(envelope.type);
  if (schema == schema_of_type_.end()) {
    const auto* descriptor =
        google::protobuf::DescriptorPool::generated_pool()->FindMessageTypeByName(envelope.type);
    if (descriptor == nullptr) {
      return false;
    }
    google::protobuf::FileDescriptorSet set;
    std::set<std::string> seen;
    add_file(descriptor->file(), seen, set);
    mcap::Schema record(envelope.type, "protobuf", set.SerializeAsString());
    writer_->addSchema(record);
    schema = schema_of_type_.emplace(envelope.type, record.id).first;
  }

  auto channel = channel_of_topic_.find(envelope.topic);
  if (channel == channel_of_topic_.end()) {
    mcap::Channel record(envelope.topic, "protobuf", schema->second);
    writer_->addChannel(record);
    channel = channel_of_topic_.emplace(envelope.topic, record.id).first;
  }

  mcap::Message message;
  message.channelId = channel->second;
  message.sequence = sequence_of_channel_[channel->second]++;
  message.logTime = log_ns;
  message.publishTime = log_ns;
  message.data = reinterpret_cast<const std::byte*>(envelope.bytes.data());
  message.dataSize = envelope.bytes.size();
  if (!writer_->write(message).ok()) {
    return false;
  }
  ++written_;
  return true;
}

void read_mcap(const std::filesystem::path& path,
               const std::function<bool(const RecordedMessage&)>& callback) {
  mcap::McapReader reader;
  auto status = reader.open(path.string());
  if (!status.ok()) {
    throw std::runtime_error("can't read " + path.string() + ": " + status.message);
  }
  // In log time order needs the message indexes. A recording whose recorder was killed has
  // none (nor does an empty one): it is read in the order it was written, which for ours is
  // the order the messages arrived.
  std::string problem;
  auto on_problem = [&](const mcap::Status& s) { problem = s.message; };
  (void)reader.readSummary(mcap::ReadSummaryMethod::AllowFallbackScan, on_problem);
  problem.clear();
  const auto& chunks = reader.chunkIndexes();
  bool indexed =
      std::any_of(chunks.begin(), chunks.end(), [](const auto& c) { return c.messageIndexLength > 0; });
  mcap::ReadMessageOptions options;
  options.readOrder = indexed ? mcap::ReadMessageOptions::ReadOrder::LogTimeOrder
                              : mcap::ReadMessageOptions::ReadOrder::FileOrder;
  for (const auto& view : reader.readMessages(on_problem, options)) {
    RecordedMessage recorded{
        Envelope{view.channel->topic, view.schema ? view.schema->name : "",
                 std::string(reinterpret_cast<const char*>(view.message.data), view.message.dataSize)},
        view.message.logTime};
    if (!callback(recorded)) {
      break;
    }
  }
  reader.close();
  if (!problem.empty()) {
    throw std::runtime_error("reading " + path.string() + ": " + problem);
  }
}

}  // namespace ksu_autonomy
