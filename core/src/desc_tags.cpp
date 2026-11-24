#include "furn/desc_tags.hpp"

#include "furn/wire.hpp"

namespace furn {

DescTags::Id DescTags::add() {
  tags_[++next_] = "";
  return next_;
}

void DescTags::set_strip(Id id, std::string prefix, std::string suffix) {
  if (prefix.empty()) strips_.erase(id);
  else strips_[id] = {std::move(prefix), std::move(suffix)};
}

std::string DescTags::strip_all(std::string text) const {
  for (const auto& [id, ps] : strips_) {
    (void)id;
    const auto& [prefix, suffix] = ps;
    std::size_t from = 0;
    for (;;) {
      const auto p = text.find(prefix, from);
      if (p == std::string::npos) break;
      std::size_t end = p + prefix.size();
      if (!suffix.empty()) {
        const auto q = text.find(suffix, end);
        if (q == std::string::npos) { from = end; continue; }
        end = q + suffix.size();
      }
      std::size_t begin = p;
      if (begin > 0 && text[begin - 1] == ' ') --begin;  // the space the tag was joined with
      text.erase(begin, end - begin);
      from = begin;
    }
  }
  return text;
}

bool DescTags::has_tags() const {
  for (const auto& [id, tag] : tags_) {
    (void)id;
    if (!tag.empty()) return true;
  }
  return false;
}

std::optional<std::string> DescTags::learn_base(std::string_view server_text) {
  if (has_base_) return std::nullopt;
  base_ = strip_all(std::string(server_text));
  has_base_ = true;
  last_change_ = false;
  if (!has_tags()) return std::nullopt;
  return wire::encode_desc(compose(), false);
}

std::string DescTags::compose() const {
  std::string out = base_;
  for (const auto& [id, tag] : tags_) {
    (void)id;
    if (tag.empty()) continue;
    if (!out.empty()) out.push_back(' ');
    out += tag;
  }
  return out;
}

std::optional<std::string> DescTags::refresh(const std::string& before) {
  if (!has_base_) return std::nullopt;  // we don't know the player's description yet
  const std::string after = compose();
  if (after == before) return std::nullopt;
  return wire::encode_desc(after, false);
}

std::optional<std::string> DescTags::set(Id id, std::string_view text) {
  const auto it = tags_.find(id);
  if (it == tags_.end()) return std::nullopt;
  // Tags are single-line.
  std::string clean(text);
  for (char& c : clean)
    if (c == '\r' || c == '\n') c = ' ';
  const std::string before = compose();
  it->second = std::move(clean);
  return refresh(before);
}

std::optional<std::string> DescTags::remove(Id id) {
  const auto it = tags_.find(id);
  if (it == tags_.end()) return std::nullopt;
  const std::string before = compose();
  tags_.erase(it);
  strips_.erase(id);
  return refresh(before);
}

std::optional<std::string> DescTags::on_outbound(std::string_view line) {
  const auto d = wire::parse_desc_line(line);
  if (!d) return std::nullopt;
  client_ = d->text;
  base_ = (!d->change && !long_.empty()) ? long_ : d->text;
  has_base_ = true;
  last_change_ = d->change;
  return wire::encode_desc(compose(), d->change);
}

std::optional<std::string> DescTags::apply_base(std::string_view text) {
  if (!has_base_) return std::nullopt;
  base_ = std::string(text);
  last_change_ = false;
  return wire::encode_desc(compose(), false);
}

std::optional<std::string> DescTags::apply_long_now() {
  if (!has_base_) return std::nullopt;
  if (!long_.empty()) return apply_base(long_);
  if (!client_.empty()) return apply_base(client_);
  return std::nullopt;
}

}  // namespace furn
