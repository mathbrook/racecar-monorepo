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
// function, only once the last one is done (on_tx_done(), from the DMA's
// transfer-complete interrupt): a transmit still going drops the new packet
// (the next one's 10 ms behind, and the status it carries is newer anyway).
//
// The ISR and the loop share only what's below, through atomics: one
// producer and one consumer each.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <atomic>

#include "command_links.hpp"

namespace links {

// A single-producer (the ISR), single-consumer (the loop) ring of whole
// packets. Full, the new packet is dropped and counted: the loop drains it
// every millisecond, so it fills only if the loop has stalled, and then the
// arbiter turns down whatever's stale in it by its counter anyway
template <size_t N> class PacketRing {
public:
  bool put(ksu::link::Status s, const ksu::link::Packet &p) {
    const uint32_t h = head.load(std::memory_order_relaxed);
    const uint32_t next = (h + 1) % N;
    if (next == tail.load(std::memory_order_acquire)) {
      const uint8_t d = dropped_.load(std::memory_order_relaxed);
      if (d < 255)
        dropped_.store(uint8_t(d + 1), std::memory_order_relaxed);
      return false;
    }
    status[h] = s;
    packets[h] = p;
    head.store(next, std::memory_order_release); // the slot before the index
    return true;
  }
  bool take(ksu::link::Status &s, ksu::link::Packet &p) {
    const uint32_t t = tail.load(std::memory_order_relaxed);
    if (t == head.load(std::memory_order_acquire))
      return false;
    s = status[t];
    p = packets[t];
    tail.store((t + 1) % N, std::memory_order_release);
    return true;
  }
  uint8_t dropped() const { return dropped_.load(std::memory_order_relaxed); }

private:
  ksu::link::Status status[N] = {};
  ksu::link::Packet packets[N];
  std::atomic<uint32_t> head{0}, tail{0};
  std::atomic<uint8_t> dropped_{0};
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
    if (s != ksu::link::Status::IDLE)
      ring.put(s, p); // an idle block (the master not there) takes no room
    if (fresh.exchange(false, std::memory_order_acquire)) {
      const uint8_t a = armed.load(std::memory_order_acquire);
      in_dma.store(a, std::memory_order_relaxed); // send() leaves it alone
      return tx_blocks[a];
    }
    // Nothing new: an empty packet, its own sequence number
    ksu::link::spi_block(ksu::link::Builder(), next_seq(), idle_block);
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
    const uint8_t a = armed.load(std::memory_order_relaxed);
    const uint8_t d = in_dma.load(std::memory_order_relaxed);
    uint8_t spare = 0;
    while (spare == a || spare == d)
      spare++;
    ksu::link::spi_block(b, next_seq(), tx_blocks[spare]);
    armed.store(spare, std::memory_order_release);
    fresh.store(true, std::memory_order_release); // the block before the flag
  }
  uint8_t dropped() const override { return ring.dropped(); }

private:
  // Both the ISR and the loop number packets
  uint8_t next_seq() { return seq.fetch_add(1, std::memory_order_relaxed); }

  PacketRing<8> ring;
  uint8_t tx_blocks[3][ksu::link::kSpiBlock];
  uint8_t idle_block[ksu::link::kSpiBlock] = {};
  std::atomic<uint8_t> armed{0}, in_dma{1};
  std::atomic<bool> fresh{false};
  std::atomic<uint8_t> seq{0};
};

class UartPort : public Port {
public:
  // The board's DMA transmit of n bytes from data: false if it couldn't start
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
  // The ISR: the DMA has sent the last packet; its buffer is free
  void on_tx_done() { in_flight.store(false, std::memory_order_release); }

  bool receive(ksu::link::Status &s, ksu::link::Packet &out) override {
    return ring.take(s, out);
  }
  void send(const ksu::link::Builder &b) override {
    if (b.empty() || tx == nullptr)
      return;
    // The DMA reads tx_buf until on_tx_done(): never written before then
    if (in_flight.load(std::memory_order_acquire)) {
      if (busy_ < 255)
        busy_++;
      return;
    }
    const size_t n = ksu::link::uart_packet(b, seq, tx_buf);
    in_flight.store(true, std::memory_order_relaxed);
    if (tx(tx_buf, n, tx_ctx)) {
      seq++;
    } else {
      in_flight.store(false, std::memory_order_relaxed);
      if (busy_ < 255)
        busy_++;
    }
  }
  uint8_t dropped() const override { return ring.dropped(); }
  uint8_t busy() const { return busy_; }

private:
  ksu::link::UartReader reader;
  ksu::link::Packet decoded;
  PacketRing<8> ring;
  Transmit tx;
  void *tx_ctx;
  uint8_t tx_buf[ksu::link::kMaxUart] = {};
  std::atomic<bool> in_flight{false};
  uint8_t seq = 0, busy_ = 0;
};

} // namespace links
