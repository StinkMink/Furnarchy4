#pragma once
// Minimal typed signal/slot with RAII connections. Single-threaded by design: all Furnarchy
// callbacks run on the client's UI thread. Safe to connect/disconnect while emitting.
#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace furn {

namespace detail {
struct SignalBase {
  virtual ~SignalBase() = default;
  virtual void disconnect(std::uint64_t id) noexcept = 0;
};
}  // namespace detail

/// Disconnects on destruction. Movable, not copyable.
class Connection {
 public:
  Connection() = default;
  Connection(std::weak_ptr<detail::SignalBase> sig, std::uint64_t id) : sig_(std::move(sig)), id_(id) {}
  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;
  Connection(Connection&& o) noexcept : sig_(std::move(o.sig_)), id_(std::exchange(o.id_, 0)) {}
  Connection& operator=(Connection&& o) noexcept {
    if (this != &o) {
      disconnect();
      sig_ = std::move(o.sig_);
      id_ = std::exchange(o.id_, 0);
    }
    return *this;
  }
  ~Connection() { disconnect(); }

  void disconnect() noexcept {
    if (id_ != 0) {
      if (auto s = sig_.lock()) s->disconnect(id_);
      id_ = 0;
    }
  }
  [[nodiscard]] bool connected() const noexcept { return id_ != 0 && !sig_.expired(); }

 private:
  std::weak_ptr<detail::SignalBase> sig_;
  std::uint64_t id_ = 0;
};

template <typename... Args>
class Signal {
 public:
  using Slot = std::function<void(Args...)>;

  Signal() : impl_(std::make_shared<Impl>()) {}

  [[nodiscard]] Connection connect(Slot slot) {
    const auto id = ++impl_->next_id;
    impl_->slots.push_back({id, std::move(slot)});
    return Connection(impl_, id);
  }

  void emit(Args... args) const {
    auto& slots = impl_->slots;
    ++impl_->emitting;
    // Index loop: slots appended during emission are visited, removed ones are skipped.
    for (std::size_t i = 0; i < slots.size(); ++i) {
      if (slots[i].fn) {
        const auto fn = slots[i].fn;  // copy: the slot may disconnect itself
        fn(args...);
      }
    }
    if (--impl_->emitting == 0) impl_->compact();
  }

  [[nodiscard]] std::size_t slot_count() const noexcept {
    return static_cast<std::size_t>(std::count_if(
        impl_->slots.begin(), impl_->slots.end(), [](const auto& s) { return static_cast<bool>(s.fn); }));
  }

 private:
  struct Entry {
    std::uint64_t id;
    Slot fn;
  };
  struct Impl final : detail::SignalBase {
    std::vector<Entry> slots;
    std::uint64_t next_id = 0;
    int emitting = 0;
    void disconnect(std::uint64_t id) noexcept override {
      for (auto& e : slots)
        if (e.id == id) e.fn = nullptr;
      if (emitting == 0) compact();
    }
    void compact() noexcept {
      slots.erase(std::remove_if(slots.begin(), slots.end(), [](const Entry& e) { return !e.fn; }),
                  slots.end());
    }
  };
  std::shared_ptr<Impl> impl_;
};

}  // namespace furn
