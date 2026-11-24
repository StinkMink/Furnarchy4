#include <utility>
#include "furn/pipeline.hpp"

#include <algorithm>

namespace furn {

Pipeline::HandlerId Pipeline::add(Stage stage, Handler handler) {
  handlers_.push_back({++next_id_, stage, std::move(handler)});
  return next_id_;
}

bool Pipeline::remove(HandlerId id) noexcept {
  const auto it = std::find_if(handlers_.begin(), handlers_.end(),
                               [id](const Entry& e) { return e.id == id && e.fn; });
  if (it == handlers_.end()) return false;
  // Don't invalidate indices of a running stage: neutralise instead of erasing.
  it->fn = nullptr;
  return true;
}

void Pipeline::run_stage(Stage stage, Line& line, Hide stage_bit) {
  // Index loop so handlers may add/remove handlers while we run.
  for (std::size_t i = 0; i < handlers_.size(); ++i) {
    if (any(line.hidden & stage_bit)) return;  // A handler hid the line from this stage.
    if (handlers_[i].stage != stage || !handlers_[i].fn) continue;
    const auto fn = handlers_[i].fn;
    fn(line);
  }
}

std::optional<std::string> Pipeline::process(std::string text, Origin origin, std::size_t number) {
  Line line;
  line.text = std::move(text);
  line.origin = origin;
  line.number = number;

  Line* const outer = std::exchange(current_, &line);
  struct Restore {
    Pipeline& p;
    Line* prev;
    ~Restore() { p.current_ = prev; }
  } restore{*this, outer};

  const auto run = [&](Stage stage, Hide bit) {
    if (any(line.hidden & bit)) return;
    line.revision = Revision::Final;
    run_stage(stage, line, bit);
  };

  run(Stage::Filters, Hide::Filters);
  run(Stage::Scripts, Hide::Scripts);

  if (!any(line.hidden & Hide::Modules)) {
    for (Revision rev : {Revision::Draft, Revision::Revising, Revision::Final}) {
      if (any(line.hidden & Hide::Modules)) break;
      line.revision = rev;
      run_stage(Stage::Modules, line, Hide::Modules);
    }
  }

  run(Stage::ScriptsLate, Hide::Scripts);
  run(Stage::World, Hide::World);

  if (any(line.hidden & Hide::Client)) return std::nullopt;
  if (finisher_) finisher_(line.text);
  return std::move(line.text);
}

}  // namespace furn
