#pragma once
// The line pipeline: the heart of Furnarchy. Every protocol line (server->client or
// client->server) walks the same ordered stages; each stage may rewrite the text or
// hide the line from later stages / the client.
//
//   Filters -> Scripts -> Modules (Draft, Revising, Final) -> ScriptsLate -> World -> [client]
//
// This reproduces core::event_inbound()/event_outbound() of Furnarchy 2 but as a
// reusable, testable component instead of a hard-wired function.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace furn {

/// Same numeric values as furn2::Hide_Flags so legacy modules keep working.
enum class Hide : std::uint32_t {
  None = 0,
  Filters = 0x1,
  Scripts = 0x2,
  Modules = 0x4,
  World = 0x8,
  Client = 0x10,
  All = 0x1F,
};
[[nodiscard]] constexpr Hide operator|(Hide a, Hide b) noexcept {
  return static_cast<Hide>(static_cast<std::uint32_t>(a) | static_cast<std::uint32_t>(b));
}
[[nodiscard]] constexpr Hide operator&(Hide a, Hide b) noexcept {
  return static_cast<Hide>(static_cast<std::uint32_t>(a) & static_cast<std::uint32_t>(b));
}
constexpr Hide& operator|=(Hide& a, Hide b) noexcept { return a = a | b; }
[[nodiscard]] constexpr bool any(Hide h) noexcept { return static_cast<std::uint32_t>(h) != 0; }

enum class Stage : std::uint8_t { Filters, Scripts, Modules, ScriptsLate, World };
enum class Revision : std::uint8_t { Draft, Revising, Final };
/// Where a line came from. Wire = the real server (inbound) or the real client (outbound).
enum class Origin : int { Wire = 0, Generated = 1 };

/// The line currently travelling through the pipeline. Handlers mutate it in place.
struct Line {
  std::string text;
  Origin origin = Origin::Wire;
  std::size_t number = 0;      ///< Sequence number within its direction.
  Revision revision = Revision::Draft;
  Hide hidden = Hide::None;    ///< Accumulated hide flags.

  /// Convenience for handlers: hide from `what` (OR-ed with existing flags).
  void hide(Hide what) noexcept { hidden |= what; }
  /// Equivalent of f2_cancelline(): hide from everything.
  void cancel() noexcept { hidden = Hide::All; }
};

class Pipeline {
 public:
  using Handler = std::function<void(Line&)>;
  using HandlerId = std::uint64_t;

  /// Adds a handler to a stage. Handlers in a stage run in registration order.
  /// The Modules stage is run once per Revision (Draft, Revising, Final); all other
  /// stages run once with revision == Final.
  HandlerId add(Stage stage, Handler handler);
  /// Runs on the final text of every line that is still going to the client/server, after all stages (so nothing can hide it).
  /// Used to put back text that was masked from scripts and modules (the login password).
  void set_finisher(std::function<void(std::string&)> f) { finisher_ = std::move(f); }
  bool remove(HandlerId id) noexcept;

  /// Runs a line through all stages. Returns the final text, or nullopt if the line
  /// was hidden from the client.
  [[nodiscard]] std::optional<std::string> process(std::string text, Origin origin,
                                                   std::size_t number);

  /// The line being processed right now (null outside of process()). This is what the
  /// legacy f2_reviseline()/f2_hideline() APIs operate on.
  [[nodiscard]] Line* current() noexcept { return current_; }

 private:
  struct Entry {
    HandlerId id;
    Stage stage;
    Handler fn;
  };
  void run_stage(Stage stage, Line& line, Hide stage_bit);

  std::function<void(std::string&)> finisher_;
  std::vector<Entry> handlers_;
  HandlerId next_id_ = 0;
  Line* current_ = nullptr;
};

}  // namespace furn
