#include "ksu_autonomy/mcap_log.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <vector>

#include "ksu/autonomy/v1/cones.pb.h"
#include "ksu/autonomy/v1/heartbeat.pb.h"

using namespace ksu_autonomy;

namespace {

std::filesystem::path temp_file(const std::string& name) {
  return std::filesystem::path(::testing::TempDir()) / name;
}

}  // namespace

TEST(McapLog, ReadsBackWhatItWroteInLogTimeOrder) {
  auto path = temp_file("round_trip.mcap");
  std::vector<Envelope> written;
  {
    McapRecorder recorder(path, {{"test", "yes"}});
    for (uint32_t i = 0; i < 10; ++i) {
      ksu::autonomy::v1::Heartbeat h;
      h.mutable_header()->set_seq(i);
      Envelope e{"heartbeat", "ksu.autonomy.v1.Heartbeat", h.SerializeAsString()};
      ksu::autonomy::v1::ConeArray cones;
      auto* cone = cones.add_cones();
      cone->set_x(i);
      cone->set_color(ksu::autonomy::v1::CONE_COLOR_BLUE);
      Envelope c{"cones", "ksu.autonomy.v1.ConeArray", cones.SerializeAsString()};
      ASSERT_TRUE(recorder.write(e, 1000 + 2 * i));
      ASSERT_TRUE(recorder.write(c, 1001 + 2 * i));
      written.push_back(e);
      written.push_back(c);
    }
    EXPECT_EQ(recorder.written(), 20u);
  }

  std::vector<RecordedMessage> read;
  read_mcap(path, [&](const RecordedMessage& m) {
    read.push_back(m);
    return true;
  });
  ASSERT_EQ(read.size(), written.size());
  for (size_t i = 0; i < read.size(); ++i) {
    EXPECT_EQ(read[i].envelope.topic, written[i].topic);
    EXPECT_EQ(read[i].envelope.type, written[i].type);
    EXPECT_EQ(read[i].envelope.bytes, written[i].bytes);
    EXPECT_EQ(read[i].log_ns, 1000 + i);
  }
}

TEST(McapLog, SkipsTypesItDoesntKnow) {
  auto path = temp_file("unknown.mcap");
  McapRecorder recorder(path);
  EXPECT_FALSE(recorder.write(Envelope{"x", "no.such.Type", "abc"}, 1));
  EXPECT_EQ(recorder.written(), 0u);
}

TEST(McapLog, StopsWhenTheCallbackSaysSo) {
  auto path = temp_file("stop.mcap");
  {
    McapRecorder recorder(path);
    ksu::autonomy::v1::Heartbeat h;
    for (int i = 0; i < 5; ++i)
      recorder.write(Envelope{"h", "ksu.autonomy.v1.Heartbeat", h.SerializeAsString()}, i);
  }
  int seen = 0;
  read_mcap(path, [&](const RecordedMessage&) { return ++seen < 2; });
  EXPECT_EQ(seen, 2);
}

TEST(McapLog, ThrowsOnAFileThatIsntThere) {
  EXPECT_THROW(read_mcap(temp_file("missing.mcap"), [](const RecordedMessage&) { return true; }),
               std::runtime_error);
}

TEST(McapLog, ReadsAnEmptyRecording) {
  auto path = temp_file("empty.mcap");
  {
    McapRecorder recorder(path);
  }
  int seen = 0;
  read_mcap(path, [&](const RecordedMessage&) { return ++seen > 0; });
  EXPECT_EQ(seen, 0);
}
