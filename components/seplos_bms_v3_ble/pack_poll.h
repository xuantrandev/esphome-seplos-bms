#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace esphome {
namespace seplos_bms_v3_ble {

// One outstanding Modbus read. Missing addresses never block the next pack.
class PackPoll {
 public:
  static constexpr uint32_t RESPONSE_TIMEOUT = 1000;
  static constexpr uint32_t PROBE_INTERVAL = 30000;
  struct Request {
    uint8_t address;
    uint16_t reg;
    uint16_t words;
  };
  void add(uint8_t address) {
    if (address >= 1 && address <= 16) packs_[address].enabled = true;
  }
  void reset() {
    for (auto &pack : packs_) {
      const bool enabled = pack.enabled;
      pack = {};
      pack.enabled = enabled;
    }
    waiting_ = false;
    second_ = false;
    cursor_ = 1;
    online_cursor_ = 1;
    probe_cursor_ = 1;
    probe_turn_ = true;
  }
  bool online(uint8_t address) const { return address <= 16 && packs_[address].online; }
  uint8_t count() const {
    uint8_t result = 0;
    for (const auto &pack : packs_) result += pack.online;
    return result;
  }
  bool next(uint32_t now, uint32_t interval, Request &request) {
    if (waiting_ && uint32_t(now - sent_) >= RESPONSE_TIMEOUT) fail();
    if (waiting_) return false;
    if (!second_) {
      // Alternate due live reads with discovery probes. Separate cursors keep
      // both groups fair without making live packs wait for 15 silent addresses.
      const uint8_t active = this->find_due_(true, online_cursor_, now, interval);
      const uint8_t probe = this->find_due_(false, probe_cursor_, now, interval);
      if (active == 0 && probe == 0) return false;
      const bool probing = probe != 0 && (probe_turn_ || active == 0);
      cursor_ = probing ? probe : active;
      auto &pack = packs_[cursor_];
      pack.probed = true;
      pack.attempted = now;
      (probing ? probe_cursor_ : online_cursor_) = cursor_ == 16 ? 1 : cursor_ + 1;
      probe_turn_ = !probing;
    }
    request = {cursor_, uint16_t(second_ ? 0x1100 : 0x1000), uint16_t(second_ ? 0x1A : 0x11)};
    waiting_ = true;
    sent_ = now;
    return true;
  }
  void fail() {
    if (!waiting_) return;
    auto &pack = packs_[cursor_];
    if (pack.failures < 3) ++pack.failures;
    if (pack.failures >= 3) pack.online = false;
    waiting_ = false;
    second_ = false;
  }
  static uint16_t crc(const uint8_t *data, size_t size) {
    uint16_t value = 0xFFFF;
    for (size_t i = 0; i < size; ++i) {
      value ^= data[i];
      for (uint8_t bit = 0; bit < 8; ++bit)
        value = (value >> 1) ^ ((value & 1) ? 0xA001 : 0);
    }
    return value;
  }
  // Returns true only for a valid data frame belonging to the current read.
  bool accept(const std::vector<uint8_t> &frame) {
    if (!waiting_ || frame.size() < 5 || frame[0] != cursor_ ||
        crc(frame.data(), frame.size() - 2) !=
            uint16_t(frame[frame.size() - 2] | (uint16_t(frame.back()) << 8))) return false;
    if (frame[1] == 0x84 && frame.size() == 5) {
      fail();
      return false;
    }
    const size_t bytes = second_ ? 52 : 34;
    if (frame[1] != 0x04 || frame[2] != bytes || frame.size() != bytes + 5) return false;
    waiting_ = false;
    if (second_) {
      packs_[cursor_].online = true;
      packs_[cursor_].failures = 0;
      second_ = false;
    } else {
      second_ = true;
    }
    return true;
  }

 private:
  struct Pack {
    bool enabled{false};
    bool online{false};
    bool probed{false};
    uint8_t failures{0};
    uint32_t attempted{0};
  };
  uint8_t find_due_(bool online, uint8_t cursor, uint32_t now, uint32_t interval) const {
    for (uint8_t i = 0; i < 16; ++i) {
      const auto &pack = packs_[cursor];
      if (pack.enabled && pack.online == online &&
          (!pack.probed || uint32_t(now - pack.attempted) >= (online ? interval : PROBE_INTERVAL)))
        return cursor;
      cursor = cursor == 16 ? 1 : cursor + 1;
    }
    return 0;
  }
  std::array<Pack, 17> packs_{};
  uint8_t cursor_{1};
  uint8_t online_cursor_{1};
  uint8_t probe_cursor_{1};
  bool probe_turn_{true};
  bool waiting_{false};
  bool second_{false};
  uint32_t sent_{0};
};

}  // namespace seplos_bms_v3_ble
}  // namespace esphome
