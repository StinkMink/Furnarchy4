#include <utility>
#include "furn/line_buffer.hpp"

#include <algorithm>

namespace furn {

void LineBuffer::push(std::string_view bytes) { buf_.append(bytes); }

std::optional<std::string> LineBuffer::pop_line() {
  const std::string_view view(buf_.data() + head_, buf_.size() - head_);
  const auto nl = view.find('\n');

  std::string line;
  if (nl != std::string_view::npos) {
    line.assign(view.substr(0, nl));
    head_ += nl + 1;
  } else if (view.size() > max_line_) {
    line.assign(view.substr(0, max_line_));
    head_ += max_line_;
    overflow_ = true;
  } else {
    return std::nullopt;
  }

  if (!line.empty() && line.back() == '\r') line.pop_back();

  // Compact occasionally so the buffer doesn't grow without bound.
  if (head_ > 4096 && head_ * 2 > buf_.size()) {
    buf_.erase(0, head_);
    head_ = 0;
  }
  return line;
}

void LineBuffer::clear() noexcept {
  buf_.clear();
  head_ = 0;
  overflow_ = false;
}

bool LineBuffer::take_overflow_flag() noexcept { return std::exchange(overflow_, false); }

std::string ByteQueue::pop(std::size_t max) {
  const auto n = std::min(max, size());
  std::string out(buf_, head_, n);
  consume(n);
  return out;
}

std::string_view ByteQueue::peek(std::size_t max) const noexcept {
  return std::string_view(buf_.data() + head_, std::min(max, size()));
}

void ByteQueue::consume(std::size_t n) noexcept {
  head_ += std::min(n, size());
  if (head_ == buf_.size()) {
    buf_.clear();
    head_ = 0;
  }
}

}  // namespace furn
