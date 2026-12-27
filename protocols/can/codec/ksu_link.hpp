#pragma once
// The on-board links between the vehicle computer's modules and its MCU (#582,
// firmware/vcu/docs/onboard-link.md): the CM5 on SPI (the MCU the slave), the Orin on a UART.
// They carry the same frames as the DAQ bus, generated codec and all (id, payload, the
// message's own counter and CRC-8), packed into one link packet; only the packet's wrapping
// differs between the two transports:
//
//   packet   kMagic | seq | n (bytes of records) | records | CRC-16 (LE, over all before it)
//   record   id (2 bytes, LE) | len | data[len]
//
//   SPI      the packet at the start of a fixed kSpiBlock-byte block, zero padded: one
//            full-duplex exchange each period, the master's packet in, the slave's out
//   UART     the packet COBS-encoded and ended by a 0 byte
//
// A packet's CRC is the link's: it catches a corrupted or misaligned transfer before any
// frame is looked at. It doesn't replace the frames' own CRC-8 and counter, which the
// receiver checks exactly as it does a CAN frame's, whatever link a frame came over. seq
// counts the sender's packets, for the link's own statistics (lost packets); safety rests
// on the frames' counters, not on it.
//
// Header-only and allocation-free: the MCU, the car computer and the sim build the same one.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace ksu::link {

constexpr uint8_t kMagic = 0xA5;    // the packet's first byte, its version too
constexpr size_t kHeader = 3;       // magic, seq, n
constexpr size_t kCrc = 2;
constexpr size_t kMaxData = 64;     // a record's data: CAN FD's largest frame
constexpr size_t kSpiBlock = 128;   // every SPI exchange, each way
constexpr size_t kMaxPacket = kSpiBlock;           // the largest packet, either transport
constexpr size_t kMaxRecords = kMaxPacket - kHeader - kCrc;
constexpr size_t kMaxFrames = 16;   // records a decoded packet holds
// A COBS-encoded packet: one overhead byte per 254, and the delimiter
constexpr size_t kMaxUart = kMaxPacket + kMaxPacket / 254 + 2;

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no reflection, no final xor
constexpr uint16_t crc16(const uint8_t *data, size_t n, uint16_t crc = 0xFFFF) {
  for (size_t i = 0; i < n; i++) {
    crc = uint16_t(crc ^ (uint16_t(data[i]) << 8));
    for (int b = 0; b < 8; b++)
      crc = uint16_t(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
  }
  return crc;
}

struct Frame {
  uint16_t id = 0;
  uint8_t len = 0;
  uint8_t data[kMaxData] = {};
};

// A packet being built: frames added until it's full
class Builder {
public:
  // False (and nothing added) if it doesn't fit
  bool add(uint16_t id, const uint8_t *data, uint8_t len) {
    if (len > kMaxData || n_ + 3 + len > kMaxRecords)
      return false;
    records_[n_++] = uint8_t(id);
    records_[n_++] = uint8_t(id >> 8);
    records_[n_++] = len;
    memcpy(records_ + n_, data, len);
    n_ += len;
    frames_++;
    return true;
  }
  size_t frames() const { return frames_; }
  bool empty() const { return frames_ == 0; }
  void clear() { n_ = frames_ = 0; }

  // The packet, sealed: its length
  size_t packet(uint8_t seq, uint8_t *out) const {
    out[0] = kMagic;
    out[1] = seq;
    out[2] = uint8_t(n_);
    memcpy(out + kHeader, records_, n_);
    const uint16_t c = crc16(out, kHeader + n_);
    out[kHeader + n_] = uint8_t(c);
    out[kHeader + n_ + 1] = uint8_t(c >> 8);
    return kHeader + n_ + kCrc;
  }

private:
  uint8_t records_[kMaxRecords] = {};
  size_t n_ = 0, frames_ = 0;
};

enum class Status : uint8_t {
  OK,
  IDLE,       // SPI: a block with no packet in it (all 0 or all 1: nobody was driving MISO)
  BAD_MAGIC,  // not a packet of ours, or misaligned
  BAD_LENGTH, // its length runs past what arrived, or a record past the packet
  BAD_CRC,
  BAD_COBS,   // UART: the encoding is broken, or too long
};

struct Packet {
  uint8_t seq = 0;
  size_t count = 0;
  Frame frames[kMaxFrames];
};

// A packet's bytes (at least the packet: an SPI block's padding after it is ignored)
inline Status decode(const uint8_t *in, size_t n, Packet &out) {
  if (n < kHeader + kCrc)
    return Status::BAD_LENGTH;
  if (in[0] != kMagic)
    return Status::BAD_MAGIC;
  const size_t body = in[2];
  if (kHeader + body + kCrc > n || body > kMaxRecords)
    return Status::BAD_LENGTH;
  const uint16_t c = uint16_t(in[kHeader + body] | (in[kHeader + body + 1] << 8));
  if (c != crc16(in, kHeader + body))
    return Status::BAD_CRC;
  out.seq = in[1];
  out.count = 0;
  for (size_t i = kHeader; i < kHeader + body;) {
    if (i + 3 > kHeader + body || out.count >= kMaxFrames)
      return Status::BAD_LENGTH;
    Frame &f = out.frames[out.count];
    f.id = uint16_t(in[i] | (in[i + 1] << 8));
    f.len = in[i + 2];
    i += 3;
    if (f.len > kMaxData || i + f.len > kHeader + body)
      return Status::BAD_LENGTH;
    memcpy(f.data, in + i, f.len);
    i += f.len;
    out.count++;
  }
  return Status::OK;
}

// --- SPI: a fixed block each way per exchange ---------------------------------------------

inline void spi_block(const Builder &b, uint8_t seq, uint8_t out[kSpiBlock]) {
  memset(out, 0, kSpiBlock);
  b.packet(seq, out);
}

inline Status from_spi_block(const uint8_t in[kSpiBlock], Packet &out) {
  bool zeros = true, ones = true;
  for (size_t i = 0; i < kSpiBlock; i++) {
    zeros = zeros && in[i] == 0x00;
    ones = ones && in[i] == 0xFF;
  }
  if (zeros || ones)
    return Status::IDLE;
  return decode(in, kSpiBlock, out);
}

// --- UART: COBS, a 0 byte between packets ---------------------------------------------------

// COBS-encode n bytes and end them with the delimiter: the bytes written (n + n/254 + 2 at most)
inline size_t cobs_encode(const uint8_t *in, size_t n, uint8_t *out) {
  size_t code_at = 0, o = 1;
  uint8_t code = 1;
  for (size_t i = 0; i < n; i++) {
    if (in[i] == 0) {
      out[code_at] = code;
      code_at = o++;
      code = 1;
      continue;
    }
    out[o++] = in[i];
    if (++code == 0xFF) {
      out[code_at] = code;
      code_at = o++;
      code = 1;
    }
  }
  out[code_at] = code;
  out[o++] = 0;
  return o;
}

// COBS-decode one packet (without its delimiter): its length, or 0 if broken
inline size_t cobs_decode(const uint8_t *in, size_t n, uint8_t *out, size_t cap) {
  size_t i = 0, o = 0;
  while (i < n) {
    const uint8_t code = in[i++];
    if (code == 0)
      return 0;
    for (uint8_t k = 1; k < code; k++) {
      if (i >= n || in[i] == 0 || o >= cap)
        return 0;
      out[o++] = in[i++];
    }
    if (code != 0xFF && i < n) {
      if (o >= cap)
        return 0;
      out[o++] = 0;
    }
  }
  return o;
}

inline size_t uart_packet(const Builder &b, uint8_t seq, uint8_t out[kMaxUart]) {
  uint8_t raw[kMaxPacket];
  const size_t n = b.packet(seq, raw);
  return cobs_encode(raw, n, out);
}

// A UART's bytes in, packets out: feed each byte; at a delimiter, what came before it
class UartReader {
public:
  // Returns true at the end of a packet (a delimiter after something), with its status
  bool feed(uint8_t byte, Status &status, Packet &out) {
    if (byte != 0) {
      if (n_ < sizeof(buf_))
        buf_[n_] = byte;
      n_++;
      return false;
    }
    if (n_ == 0)
      return false; // back-to-back delimiters: nothing
    uint8_t raw[kMaxPacket];
    const size_t len = n_ <= sizeof(buf_) ? cobs_decode(buf_, n_, raw, sizeof(raw)) : 0;
    n_ = 0;
    status = len == 0 ? Status::BAD_COBS : decode(raw, len, out);
    return true;
  }

private:
  uint8_t buf_[kMaxUart] = {};
  size_t n_ = 0;
};

// A link's own statistics, at the receiver
struct Stats {
  uint32_t good = 0, bad = 0, lost = 0; // packets: decoded, turned down, missing by seq
  void count(Status s, const Packet &p) {
    if (s == Status::IDLE)
      return;
    if (s != Status::OK) {
      bad++;
      return;
    }
    if (seen_)
      lost += uint8_t(p.seq - last_seq_ - 1);
    seen_ = true;
    last_seq_ = p.seq;
    good++;
  }

private:
  bool seen_ = false;
  uint8_t last_seq_ = 0;
};

} // namespace ksu::link
