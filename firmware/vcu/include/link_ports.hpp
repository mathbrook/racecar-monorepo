#pragma once
// The MCU's ends of the on-board links on the vehicle computer's STM32H7
// (docs/onboard-link.md, "Hardware"): the part between the DMA and the VCU's
// links::Port, with no register in it, so it's tested natively. The register
// and DMA set-up that calls into it is the board's, and isn't written yet:
// the VCU still builds for the Teensy 4.1 (the current car), which has no
// on-board link.
//
// SPI (the CM5's, SPI1: the CM5 the master, the MCU the slave). Every
// exchange is one kSpiBlock each way, NSS low for the whole block. The DMA
// streams the master's block into an RX buffer and the armed TX block out at
// the same time; at the end of the transfer (EOT, or NSS rising) the ISR
// calls on_exchange() with the block received, and gets back the block to
// arm for the next one. So the MCU's replies ride the exchange after the
// one they answer, as a slave's must: SPI's full duplex, one block late.
//
// UART (the Orin's; instance, pins and baud TBD, #581). RX: circular DMA with
// the idle-line interrupt, each burst handed to on_rx_bytes(). TX: send()
// COBS-encodes the replies and starts a DMA transmit through the board's
// function; a transmit still going drops the packet (the next one's 10 ms
// behind, and the status it carries is the newest anyway).
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "command_links.hpp"

namespace links {

// A single-producer, single-consumer ring of whole packets: the ISR puts,
// the loop takes. Full: the newest is dropped (and counted)
template <size_t N> class PacketRing {
public:
  bool put(ksu::link::Status s, const ksu::link::Packet &p) {
    const uint32_t h = head, next = (h + 1) % N;
    if (next == tail) {
      if (dropped_ < 255)
        dropped_++;
      return false;
    }
    status[h] = s;
    packets[h] = p;
    head = next;
    return true;
  }
  bool take(ksu::link::Status &s, ksu::link::Packet &p) {
    const uint32_t t = tail;
    if (t == head)
      return false;
    s = status[t];
    p = packets[t];
    tail = (t + 1) % N;
    return true;
  }
  uint8_t dropped() const { return dropped_; }

private:
  ksu::link::Status status[N] = {};
  ksu::link::Packet packets[N];
  volatile uint32_t head = 0, tail = 0;
  uint8_t dropped_ = 0;
};

class SpiSlavePort : public Port {
public:
  SpiSlavePort() { memset(tx_blocks, 0, sizeof(tx_blocks)); }

  // The ISR, at the end of an exchange: the block the master sent. Returns
  // the block to arm for the next exchange (the newest replies, or an empty
  // packet so the master still hears the MCU)
  const uint8_t *on_exchange(const uint8_t rx[ksu::link::kSpiBlock]) {
    ksu::link::Packet p;
    const ksu::link::Status s = ksu::link::from_spi_block(rx, p);
    ring.put(s, p);
    if (fresh) {
      fresh = false;
      in_dma = armed; // the DMA reads it now: send() leaves it alone
      return tx_blocks[in_dma];
    }
    // Nothing new: an empty packet, its own sequence number
    ksu::link::spi_block(ksu::link::Builder(), seq++, idle_block);
    return idle_block;
  }

  bool receive(ksu::link::Status &s, ksu::link::Packet &out) override {
    return ring.take(s, out);
  }
  // The loop's replies, armed for the next exchange: built in a buffer that
  // is neither armed nor the DMA's, then swapped in (three: the ISR may take
  // the armed one at any moment)
  void send(const ksu::link::Builder &b) override {
    if (b.empty())
      return;
    uint8_t spare = 0;
    while (spare == armed || spare == in_dma)
      spare++;
    ksu::link::spi_block(b, seq++, tx_blocks[spare]);
    armed = spare;
    fresh = true;
  }
  uint8_t dropped() const { return ring.dropped(); }

private:
  PacketRing<8> ring;
  uint8_t tx_blocks[3][ksu::link::kSpiBlock];
  uint8_t idle_block[ksu::link::kSpiBlock] = {};
  volatile uint8_t armed = 0, in_dma = 1;
  volatile bool fresh = false;
  uint8_t seq = 0;
};

class UartPort : public Port {
public:
  // The board's DMA transmit: false if one is still going
  using Transmit = bool (*)(const uint8_t *data, size_t n, void *ctx);
  explicit UartPort(Transmit transmit = nullptr, void *ctx = nullptr)
      : tx(transmit), tx_ctx(ctx) {}

  // The ISR (idle line, or the circular buffer's half/full): bytes received
  void on_rx_bytes(const uint8_t *data, size_t n) {
    for (size_t i = 0; i < n; i++) {
      ksu::link::Status s;
      if (reader.feed(data[i], s, decoded))
        ring.put(s, decoded);
    }
  }

  bool receive(ksu::link::Status &s, ksu::link::Packet &out) override {
    return ring.take(s, out);
  }
  void send(const ksu::link::Builder &b) override {
    if (b.empty() || tx == nullptr)
      return;
    // The DMA reads from here until it's done: a busy transmit keeps it
    const size_t n = ksu::link::uart_packet(b, seq, tx_buf);
    if (tx(tx_buf, n, tx_ctx))
      seq++;
    else if (busy_ < 255)
      busy_++;
  }
  uint8_t dropped() const { return ring.dropped(); }
  uint8_t busy() const { return busy_; }

private:
  ksu::link::UartReader reader;
  ksu::link::Packet decoded;
  PacketRing<8> ring;
  Transmit tx;
  void *tx_ctx;
  uint8_t tx_buf[ksu::link::kMaxUart] = {};
  uint8_t seq = 0, busy_ = 0;
};

} // namespace links
