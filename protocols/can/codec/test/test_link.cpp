// The on-board links' packets (ksu_link.hpp, #582): built with a car's ksu_can.hpp, so a real
// command frame goes through both transports and comes out as the codec's Rx accepts it.
//
//   test_link
#include "ksu_can.hpp"
#include "ksu_link.hpp"

#include <cstdio>
#include <cstring>

using namespace ksu;

static int failures = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    if (!(cond)) {                                                             \
      failures++;                                                              \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
    }                                                                          \
  } while (0)

// A sealed dv_drive_command, as the stack sends it
static uint8_t drive_frame(uint8_t out[8], uint8_t counter) {
  can::Tx<can::dv_drive_command> tx;
  tx.set_counter(counter);
  tx.msg.dv_torque_request = 42.5;
  tx.msg.dv_steering_angle = -3.25;
  return tx.encode(out);
}

static void test_crc16_check_value() {
  // CRC-16/CCITT-FALSE's check value
  const uint8_t s[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  CHECK(link::crc16(s, sizeof(s)) == 0x29B1);
}

static void test_spi_round_trip_into_rx() {
  uint8_t f[8];
  const uint8_t n = drive_frame(f, 3);
  link::Builder b;
  CHECK(b.add(can::dv_drive_command::kId, f, n));
  uint8_t block[link::kSpiBlock];
  link::spi_block(b, 7, block);
  link::Packet p;
  CHECK(link::from_spi_block(block, p) == link::Status::OK);
  CHECK(p.seq == 7 && p.count == 1);
  CHECK(p.frames[0].id == can::dv_drive_command::kId && p.frames[0].len == n);
  CHECK(std::memcmp(p.frames[0].data, f, n) == 0);
  // The frame's own protection still holds after the link
  can::Rx<can::dv_drive_command> rx;
  CHECK(rx.on_frame(p.frames[0].data, p.frames[0].len, 100) == can::Rx<can::dv_drive_command>::OK);
}

static void test_spi_idle_and_corrupt() {
  uint8_t block[link::kSpiBlock] = {};
  link::Packet p;
  CHECK(link::from_spi_block(block, p) == link::Status::IDLE);
  std::memset(block, 0xFF, sizeof(block));
  CHECK(link::from_spi_block(block, p) == link::Status::IDLE);

  uint8_t f[8];
  link::Builder b;
  b.add(can::dv_drive_command::kId, f, drive_frame(f, 0));
  link::spi_block(b, 0, block);
  block[5] ^= 0x01; // a bit flipped on the wire
  CHECK(link::from_spi_block(block, p) == link::Status::BAD_CRC);
  link::spi_block(b, 0, block);
  block[0] = 0x5A; // a block read a byte late
  CHECK(link::from_spi_block(block, p) == link::Status::BAD_MAGIC);
  link::spi_block(b, 0, block);
  block[2] = 200; // a length past the block
  CHECK(link::from_spi_block(block, p) == link::Status::BAD_LENGTH);
}

static void test_builder_capacity() {
  link::Builder b;
  uint8_t f[8] = {};
  size_t added = 0;
  while (b.add(0x123, f, 8))
    added++;
  CHECK(added == link::kMaxRecords / 11);
  uint8_t block[link::kSpiBlock];
  link::spi_block(b, 1, block);
  link::Packet p;
  CHECK(link::from_spi_block(block, p) == link::Status::OK && p.count == added);
  uint8_t big[link::kMaxData + 1] = {};
  link::Builder c;
  CHECK(!c.add(1, big, sizeof(big)));
}

static void test_cobs_known_vectors() {
  // From the COBS paper / Wikipedia's examples
  const uint8_t a[] = {0x00};
  const uint8_t a_enc[] = {0x01, 0x01, 0x00};
  const uint8_t b[] = {0x11, 0x22, 0x00, 0x33};
  const uint8_t b_enc[] = {0x03, 0x11, 0x22, 0x02, 0x33, 0x00};
  uint8_t out[16], dec[16];
  CHECK(link::cobs_encode(a, sizeof(a), out) == sizeof(a_enc) && std::memcmp(out, a_enc, sizeof(a_enc)) == 0);
  CHECK(link::cobs_encode(b, sizeof(b), out) == sizeof(b_enc) && std::memcmp(out, b_enc, sizeof(b_enc)) == 0);
  CHECK(link::cobs_decode(b_enc, sizeof(b_enc) - 1, dec, sizeof(dec)) == sizeof(b));
  CHECK(std::memcmp(dec, b, sizeof(b)) == 0);
  // 254 non-zero bytes and more: the 0xFF block
  uint8_t long_in[300], long_enc[310], long_dec[300];
  for (size_t i = 0; i < sizeof(long_in); i++)
    long_in[i] = uint8_t(i % 255 + 1);
  const size_t n = link::cobs_encode(long_in, sizeof(long_in), long_enc);
  CHECK(long_enc[0] == 0xFF && long_enc[n - 1] == 0);
  for (size_t i = 0; i + 1 < n; i++)
    CHECK(long_enc[i] != 0);
  CHECK(link::cobs_decode(long_enc, n - 1, long_dec, sizeof(long_dec)) == sizeof(long_in));
  CHECK(std::memcmp(long_dec, long_in, sizeof(long_in)) == 0);
}

static void test_uart_stream() {
  uint8_t f1[8], f2[8];
  link::Builder b;
  b.add(can::dv_drive_command::kId, f1, drive_frame(f1, 1));
  can::Tx<can::dv_regen_command> regen;
  b.add(can::dv_regen_command::kId, f2, regen.encode(f2));
  uint8_t wire[3 * link::kMaxUart];
  size_t n = link::uart_packet(b, 9, wire);
  // Line noise between packets, ended by a delimiter: one bad packet, then the good one
  uint8_t noise[] = {0x13, 0x37, 0x00};
  uint8_t stream[sizeof(noise) + sizeof(wire)];
  std::memcpy(stream, noise, sizeof(noise));
  std::memcpy(stream + sizeof(noise), wire, n);
  n += sizeof(noise);

  link::UartReader r;
  link::Packet p;
  link::Status s = link::Status::OK;
  link::Stats stats;
  int packets = 0, good = 0;
  for (size_t i = 0; i < n; i++) {
    if (r.feed(stream[i], s, p)) {
      packets++;
      stats.count(s, p);
      if (s == link::Status::OK) {
        good++;
        CHECK(p.seq == 9 && p.count == 2);
        CHECK(p.frames[0].id == can::dv_drive_command::kId);
        CHECK(p.frames[1].id == can::dv_regen_command::kId);
        CHECK(std::memcmp(p.frames[0].data, f1, 8) == 0);
      }
    }
  }
  CHECK(packets == 2 && good == 1);
  CHECK(stats.good == 1 && stats.bad == 1);

  // A flipped bit inside a packet: its CRC turns it down
  n = link::uart_packet(b, 10, wire);
  wire[4] = wire[4] == 0x01 ? 0x02 : 0x01;
  bool ended = false;
  for (size_t i = 0; i < n; i++)
    ended = r.feed(wire[i], s, p) || ended;
  CHECK(ended && s != link::Status::OK);

  // Seq gaps count as lost
  link::Stats gaps;
  link::Packet q;
  q.seq = 250;
  gaps.count(link::Status::OK, q);
  q.seq = 253;
  gaps.count(link::Status::OK, q);
  CHECK(gaps.lost == 2 && gaps.good == 2);
}

int main() {
  test_crc16_check_value();
  test_spi_round_trip_into_rx();
  test_spi_idle_and_corrupt();
  test_builder_capacity();
  test_cobs_known_vectors();
  test_uart_stream();
  if (failures) {
    std::fprintf(stderr, "%d failures\n", failures);
    return 1;
  }
  std::printf("link: all passed\n");
  return 0;
}
