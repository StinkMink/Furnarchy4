#pragma once
// Byte-stream <-> line adapters for the Furcadia wire protocol (LF terminated).
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace furn {

/// Accumulates raw bytes and yields complete lines (terminator and a trailing CR removed).
/// A runaway line longer than `max_line` is emitted truncated instead of growing forever.
class LineBuffer {
 public:
  explicit LineBuffer(std::size_t max_line = 64 * 1024) : max_line_(max_line) {}

  void push(std::string_view bytes);
  [[nodiscard]] std::optional<std::string> pop_line();
  void clear() noexcept;
  [[nodiscard]] std::size_t pending() const noexcept { return buf_.size() - head_; }
  /// True if a line was force-split because it exceeded max_line (cleared on read).
  [[nodiscard]] bool take_overflow_flag() noexcept;

 private:
  std::string buf_;
  std::size_t head_ = 0;
  std::size_t max_line_;
  bool overflow_ = false;
};

/// FIFO of bytes waiting to be handed to a consumer in arbitrary-size reads.
class ByteQueue {
 public:
  void push(std::string_view bytes) { buf_.append(bytes); }
  /// Removes and returns up to `max` bytes.
  [[nodiscard]] std::string pop(std::size_t max);
  /// Returns up to `max` bytes without removing them.
  [[nodiscard]] std::string_view peek(std::size_t max) const noexcept;
  void consume(std::size_t n) noexcept;
  [[nodiscard]] std::size_t size() const noexcept { return buf_.size() - head_; }
  [[nodiscard]] bool empty() const noexcept { return size() == 0; }
  void clear() noexcept {
    buf_.clear();
    head_ = 0;
  }

 private:
  std::string buf_;
  std::size_t head_ = 0;
};

}  // namespace furn
