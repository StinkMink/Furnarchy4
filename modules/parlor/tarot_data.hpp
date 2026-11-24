#pragma once
// Tarot data (from the Coin, Cards and Tarot plugin).
#include <array>
namespace parlor::data {
struct Major { const char* name; const char* up; const char* rev; };
struct Pair { const char* name; const char* meaning; };
inline constexpr std::array<Major,22> kMajor = {{
  {"The Fool", "new beginnings, a leap of faith", "recklessness, holding back"},
  {"The Magician", "skill and willpower, making things happen", "trickery, wasted talent"},
  {"The High Priestess", "intuition, secrets, inner voice", "hidden motives, ignoring your instincts"},
  {"The Empress", "abundance, nurture, creativity", "smothering, creative block"},
  {"The Emperor", "structure, authority, stability", "rigidity, domineering"},
  {"The Hierophant", "tradition, guidance, learning", "breaking convention, bad advice"},
  {"The Lovers", "union, choices from the heart", "disharmony, a hard choice avoided"},
  {"The Chariot", "determination, victory through focus", "losing direction, aggression"},
  {"Strength", "courage, patience, quiet confidence", "self-doubt, raw impulse"},
  {"The Hermit", "solitude, reflection, seeking wisdom", "isolation, refusing help"},
  {"Wheel of Fortune", "change, cycles, luck turning", "bad timing, resisting change"},
  {"Justice", "fairness, truth, cause and effect", "unfairness, dodging consequences"},
  {"The Hanged Man", "pause, surrender, a new view", "stalling, pointless sacrifice"},
  {"Death", "an ending that clears the way", "clinging to what is over"},
  {"Temperance", "balance, moderation, patience", "excess, out of balance"},
  {"The Devil", "attachments, temptation, shadow", "breaking free, reclaiming power"},
  {"The Tower", "sudden upheaval, a revelation", "avoiding disaster, slow collapse"},
  {"The Star", "hope, renewal, calm", "discouragement, lost faith"},
  {"The Moon", "illusion, dreams, uncertainty", "confusion lifting, fear released"},
  {"The Sun", "joy, success, vitality", "temporary clouds, dimmed joy"},
  {"Judgement", "awakening, a calling, forgiveness", "self-doubt, ignoring the call"},
  {"The World", "completion, wholeness, a journey done", "unfinished business, delays"}}};
inline constexpr std::array<Pair,14> kRanks = {{
  {"Ace", "a fresh start"},
  {"Two", "balance and choice"},
  {"Three", "growth and teamwork"},
  {"Four", "stability, a pause"},
  {"Five", "conflict and challenge"},
  {"Six", "harmony, moving on"},
  {"Seven", "reflection and effort"},
  {"Eight", "movement and skill"},
  {"Nine", "near completion, resilience"},
  {"Ten", "a cycle ending"},
  {"Page", "curiosity and news"},
  {"Knight", "drive and pursuit"},
  {"Queen", "mastery with care"},
  {"King", "command and experience"}}};
inline constexpr std::array<Pair,4> kSuits = {{
  {"Wands", "passion and action"},
  {"Cups", "feelings and relationships"},
  {"Swords", "thought and conflict"},
  {"Pentacles", "work and money"}}};
}  // namespace parlor::data
