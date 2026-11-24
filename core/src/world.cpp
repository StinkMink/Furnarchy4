#include "furn/world.hpp"

#include "furn/protocol.hpp"
#include "furn/text.hpp"
#include "furn/wire.hpp"

namespace furn {
namespace {
std::string norm(std::string_view s) {
  std::string o = text::to_lower(s);
  for (auto& c : o)
    if (c == '|') c = ' ';
  return o;
}
}  // namespace

void World::reset() {
  avatars_.clear();
  camera_.reset();
}

void World::feed(std::string_view l) {
  using namespace protocol;
  if (l.empty()) return;
  switch (l[0]) {
    case '@':
      if (l.size() >= 5) camera_ = {static_cast<int>(decode_b95(l.substr(1, 2))), static_cast<int>(decode_b95(l.substr(3, 2)))};
      break;
    case '<': {  // <uid4 x2 y2 frame2 name colours flags
      if (l.size() < 11) break;
      Avatar a;
      a.uid = decode_b220(l.substr(1, 4));
      a.x = static_cast<int>(decode_b220(l.substr(5, 2)));
      a.y = static_cast<int>(decode_b220(l.substr(7, 2)));
      a.frame = decode_b220(l.substr(9, 2));
      a.rest = std::string(l.substr(11));
      if (!a.rest.empty()) {
        const unsigned n = static_cast<unsigned char>(a.rest[0]) >= 35 ? static_cast<unsigned char>(a.rest[0]) - 35u : 0u;
        a.name = wire::display_name(std::string_view(a.rest).substr(1, n));
      }
      avatars_[a.uid] = std::move(a);
      break;
    }
    case '/':  // tween: uid4 x2 y2 frame2
    case 'A':
    case 'D': {
      if (l.size() < 11) break;
      const auto it = avatars_.find(decode_b220(l.substr(1, 4)));
      if (it == avatars_.end()) break;
      it->second.x = static_cast<int>(decode_b220(l.substr(5, 2)));
      it->second.y = static_cast<int>(decode_b220(l.substr(7, 2)));
      it->second.frame = decode_b220(l.substr(9, 2));
      break;
    }
    case 'C': {  // hide: uid4 x2 y2
      if (l.size() < 9) break;
      const auto it = avatars_.find(decode_b220(l.substr(1, 4)));
      if (it == avatars_.end()) break;
      it->second.x = static_cast<int>(decode_b220(l.substr(5, 2)));
      it->second.y = static_cast<int>(decode_b220(l.substr(7, 2)));
      break;
    }
    case 'B': {  // recolour: uid4 frame2 colours
      if (l.size() < 7) break;
      if (const auto it = avatars_.find(decode_b220(l.substr(1, 4))); it != avatars_.end())
        it->second.frame = decode_b220(l.substr(5, 2));
      break;
    }
    case ')':
      if (l.size() >= 5) avatars_.erase(decode_b220(l.substr(1, 4)));
      break;
    default: break;
  }
}

std::vector<Avatar> World::avatars() const {
  std::vector<Avatar> v;
  v.reserve(avatars_.size());
  for (const auto& [uid, a] : avatars_) v.push_back(a);
  return v;
}

const Avatar* World::find_uid(std::uint32_t uid) const {
  const auto it = avatars_.find(uid);
  return it == avatars_.end() ? nullptr : &it->second;
}

const Avatar* World::find_name(std::string_view name, bool prefix) const {
  const std::string want = norm(name);
  if (want.empty()) return nullptr;
  for (const auto& [uid, a] : avatars_) {
    const std::string have = norm(a.name);
    if (prefix ? have.rfind(want, 0) == 0 : have == want) return &a;
  }
  return nullptr;
}

std::string World::create_line(std::uint32_t uid) const {
  const Avatar* a = find_uid(uid);
  if (!a) return {};
  return "<" + protocol::encode_b220(a->uid, 4) + protocol::encode_b220(static_cast<unsigned>(a->x), 2) +
         protocol::encode_b220(static_cast<unsigned>(a->y), 2) + protocol::encode_b220(a->frame, 2) + a->rest;
}

std::string World::camera_line(int x, int y) {
  return "@" + protocol::encode_b95(static_cast<unsigned>(x), 2) + protocol::encode_b95(static_cast<unsigned>(y), 2);
}

}  // namespace furn
