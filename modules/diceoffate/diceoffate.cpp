// Dice of Fate: choose the outcome shown for a roll. Type: roll 1d20=15 [optional message]
// Port of the original JavaScript module (1.0.1).
#include <windows.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "furn/module.hpp"
#include "roll_logic.hpp"

class DiceOfFate final : public furn::Module {
 public:
  explicit DiceOfFate(const FurnHost& h) : Module(h) {}

  void on_outbound(const FurnLine& line) override {
    if (line.origin != FURN_ORIGIN_WIRE || !line.text || line.text[0] != '"') return;  // speech only
    const auto parsed = diceoffate::parse(line.text + 1);
    if (!parsed) return;
    const std::string name = player_name();
    if (name.empty()) {
      speak("Dice of Fate: Cannot generate command - player name not found (are you logged in?)", true);
      hide_line();
      return;
    }
    const auto body = diceoffate::build(*parsed, name, !waived());
    if (!body) {
      speak("Dice of Fate: Error: Input strings are too long for the buffer!", true);
      hide_line();
      return;
    }
    revise_line("\"" + *body);
  }

  // The launch.ini of the proxy this module is installed in (<proxy>/modules/<module>/<module>.dll).
  static bool waived() {
    HMODULE self = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(&waived), &self);
    char b[MAX_PATH] = {};
    if (!self || !GetModuleFileNameA(self, b, MAX_PATH)) return false;
    std::ifstream f(std::filesystem::path(b).parent_path().parent_path().parent_path() / "launch.ini");
    std::ostringstream ss;
    ss << f.rdbuf();
    return diceoffate::tag_waived(ss.str());
  }

  void on_configure() override {
    explain("<b>Dice of Fate</b> lets you pick an outcome for your standard rolls. "
          "Example: <code>roll 1d20=15 [optional message]</code>. "
          "The part after = is the outcome shown; it can be any text without spaces (e.g. =Critical!). "
          "Every roll made this way ends with [DoF], so other players can tell the result was chosen.");
  }
};

FURN_DEFINE_MODULE(DiceOfFate, "Dice of Fate", "1.0.1", "Furnarchy 4 (after the original module by me@merklejerk.com)",
                   "Lets you choose an outcome for roll commands")
