#include "furn/furc_art.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

namespace furn::art {
namespace fs = std::filesystem;

int segment_code(Part p) {
  static const int k[kParts] = {15, 4, 13, 3, 1, 6, 9, 2, 14, 12};
  return k[p];
}

namespace {
const char* const kFiles[kParts] = {"fur.txt", "marking.txt", "hair.txt", "eye.txt", "badge.txt", "vest.txt", "bracer.txt", "cape.txt", "boot.txt", "pants.txt"};


/// "CloudyGray" -> "Cloudy Gray"
std::string spaced(const std::string& s) {
  std::string o;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (i > 0 && std::isupper(static_cast<unsigned char>(s[i])) && std::islower(static_cast<unsigned char>(s[i - 1]))) o += ' ';
    o += s[i];
  }
  return o;
}

std::string lower(std::string s) {
  for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}
}  // namespace

Library::Library(const fs::path& dir) : root_(dir) {
  load_code_overrides({});
  // Dynamic avatars: the client keeps them outside its own folder.
  if (const char* env = std::getenv("FURC_DYNAMICAVATARS"); env && *env) dyn_dir_ = fs::path(env);
  else if (const char* pd = std::getenv("ProgramData"); pd && *pd) dyn_dir_ = fs::path(pd) / "Dragon's Eye Productions" / "Furcadia" / "Dynamic Avatars";
  // Palette: 256 RGB triples.
  {
    std::ifstream in(dir / "patches" / "default" / "palette.act", std::ios::binary);
    std::vector<char> b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (b.size() >= 768) {
      for (std::size_t i = 0; i < 256; ++i)
        palette_[i] = Rgb{static_cast<std::uint8_t>(b[i * 3]), static_cast<std::uint8_t>(b[i * 3 + 1]), static_cast<std::uint8_t>(b[i * 3 + 2])};
      palette_ok_ = true;
    }
  }
  // Colour name -> RGB, then each part's list of names in code order.
  std::map<std::string, Rgb> rgb;
  {
    std::ifstream in(dir / "data" / "colors" / "colors.txt");
    for (std::string line; std::getline(in, line);) {
      std::istringstream ls(line);
      std::string name;
      int r, g, b;
      if (ls >> name >> r >> g >> b) rgb[lower(name)] = Rgb{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g), static_cast<std::uint8_t>(b)};
    }
  }
  for (int p = 0; p < kParts; ++p) {
    std::ifstream in(dir / "data" / "colors" / kFiles[p]);
    std::map<int, std::string> by;
    for (std::string line; std::getline(in, line);) {
      std::istringstream ls(line);
      int idx;
      std::string name;
      if (!(ls >> idx >> name) || idx < 0) continue;
      by[idx] = name;
    }
    auto& names = colors_[static_cast<std::size_t>(p)];
    auto& base = base_index_[static_cast<std::size_t>(p)];
    for (const auto& [idx, name] : by) {
      while (static_cast<int>(names.size()) < idx) { names.push_back("Color " + std::to_string(names.size())); base.push_back(-1); }
      names.push_back(spaced(name));
      int bi = -1;
      const auto it = rgb.find(lower(name));
      if (it != rgb.end() && palette_ok_) {
        for (int k = 0; k < 256; ++k)
          if (palette_[static_cast<std::size_t>(k)].r == it->second.r && palette_[static_cast<std::size_t>(k)].g == it->second.g && palette_[static_cast<std::size_t>(k)].b == it->second.b) { bi = k; break; }
      }
      base.push_back(bi);
    }
  }
  // The species files and the avatars named inside them.
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(dir / "patches" / "default", ec)) {
    const std::string n = lower(e.path().filename().string());
    if (n.rfind("species", 0) != 0 || e.path().extension() != ".fox") continue;
    const int num = std::atoi(n.c_str() + 7);
    if (num <= 0) continue;
    auto names = fox::Fox5::read_names(e.path());
    if (names.empty()) continue;
    files_.push_back({num, std::move(names)});
  }
  std::sort(files_.begin(), files_.end(), [](const FileInfo& a, const FileInfo& b) { return a.file < b.file; });
  for (const auto& f : files_)
    if (f.names[0].rfind("Default ", 0) == 0) species_.push_back({f.file - 1, f.names[0].substr(8), f.file - 1});
}

std::optional<Rgb> Library::swatch(Part p, int i) const {
  const auto& b = base_index_[static_cast<std::size_t>(p)];
  if (i < 0 || static_cast<std::size_t>(i) >= b.size() || b[static_cast<std::size_t>(i)] < 0 || !palette_ok_) return std::nullopt;
  return palette_[static_cast<std::size_t>(b[static_cast<std::size_t>(i)])];
}

namespace {
bool key_green(const Rgb& c) { return c.r == 0 && c.g == 247 && c.b == 55; }
int distance(const Rgb& a, const Rgb& b) { return std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b); }
}  // namespace

// A colour is a ramp of palette entries; the art's shade (24 = darkest .. 192 = lightest) walks along it around the base entry.
Rgb Library::shade(int base, int b) const {
  int lo = base, hi = base;
  while (lo > 0 && !key_green(palette_[static_cast<std::size_t>(lo - 1)]) && distance(palette_[static_cast<std::size_t>(lo - 1)], palette_[static_cast<std::size_t>(lo)]) < 150) --lo;
  while (hi < 255 && !key_green(palette_[static_cast<std::size_t>(hi + 1)]) && distance(palette_[static_cast<std::size_t>(hi + 1)], palette_[static_cast<std::size_t>(hi)]) < 150) ++hi;
  const double pos = static_cast<double>(base) - (static_cast<double>(b) / 24.0 - 4.0);  // lighter shade = lower palette index
  const double clamped = std::clamp(pos, static_cast<double>(lo), static_cast<double>(hi));
  const int i0 = static_cast<int>(std::floor(clamped));
  const int i1 = std::min(i0 + 1, hi);
  const double t = clamped - i0;
  const Rgb& a = palette_[static_cast<std::size_t>(i0)];
  const Rgb& c = palette_[static_cast<std::size_t>(i1)];
  const auto mix = [&](int x, int y) { return static_cast<std::uint8_t>(std::lround(x + (y - x) * t)); };
  return Rgb{mix(a.r, c.r), mix(a.g, c.g), mix(a.b, c.b)};
}

namespace {
// Colour codes the person reported as wrong that the client's own rule (species number = digit + 1) can't explain:
// kept as overrides until the source of those codes is known. species:N is a species file number, da:N a DPlayerN file.
const std::map<int, std::pair<const char*, int>> kReported = {{30, {"species", 96}}, {166, {"da", 190}}};
}  // namespace

Library::Decoded Library::decode_species(int code) const {
  const auto first = [&] { return Decoded{species_.empty() ? 0 : species_.front().digit, 0, 0}; };
  const auto known = [&](int file) {
    for (const auto& s : species_) if (s.digit == file - 1) return true;
    return false;
  };
  if (const auto o = overrides_.find(code); o != overrides_.end()) {
    Decoded d = o->second;
    if (d.dynamic > 0) { d.species = first().species; return d; }
    return known(d.species + 1) ? d : first();
  }
  // The client's rule (Furcadia.exe): a 't' code's species number is the digit plus 1, and that number is the avatar ID
  // of the wiki's full list: 1-10 stock species, 11-59 wings (tens digit = wing type, units = base species),
  // 96-134 the species files, 136 and up dynamic avatars (DPlayerN, N = ID - 135).
  const int id = code + 1;
  if (id >= 136) {
    load_dynamic();
    for (const auto& d : dyn_)
      if (d.n == id - 135) return {first().species, d.n, 0};
    return first();
  }
  if (id >= 11 && id <= 59 && id % 10 != 0 && known(id % 10)) return {id % 10 - 1, 0, id / 10};
  if (known(id)) return {id - 1, 0, 0};
  return first();
}

int Library::resolve_species(int code) const { return decode_species(code).species; }

int Library::species_code(int digit) const {
  for (const auto& s : species_)
    if (s.digit == digit) return s.code;
  return digit;
}

void Library::load_code_overrides(const fs::path& ini) {
  overrides_.clear();
  for (const auto& [k, v] : kReported)
    overrides_[k] = std::string(v.first) == "da" ? Decoded{0, v.second, 0} : Decoded{v.second - 1, 0, 0};
  std::ifstream in(ini);
  for (std::string l; std::getline(in, l);) {
    while (!l.empty() && (l.back() == '\r' || l.back() == '\n' || l.back() == ' ')) l.pop_back();
    const auto eq = l.find('=');
    if (l.empty() || l[0] == ';' || l[0] == '#' || eq == std::string::npos) continue;
    const auto colon = l.find(':', eq);
    if (colon == std::string::npos) continue;
    try {
      const int code = std::stoi(l.substr(0, eq));
      std::string kind = l.substr(eq + 1, colon - eq - 1);
      for (auto& ch : kind) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
      const int n = std::stoi(l.substr(colon + 1));
      if (kind == "da") overrides_[code] = Decoded{0, n, 0};
      else if (kind == "species") overrides_[code] = Decoded{n - 1, 0, 0};
    } catch (...) {}
  }
}

std::vector<Library::DigoEntry> Library::digos(int species_digit) const {
  species_digit = resolve_species(species_digit);
  std::vector<DigoEntry> out{{"(None)", 0, false, 0}};
  for (const auto& f : files_) {
    if (f.file == species_digit + 1) {
      for (std::size_t i = 1; i < f.names.size(); ++i) {
        const auto dash = f.names[i].find(" - ");
        out.push_back({dash == std::string::npos ? f.names[i] : f.names[i].substr(dash + 3), f.file, true, static_cast<int>(i)});
      }
    }
  }
  for (const auto& f : files_)
    if (f.names[0].rfind("Default ", 0) != 0) out.push_back({f.names[0], f.file, false, 0});
  load_dynamic();
  for (const auto& d : dyn_) out.push_back({d.label, 0, false, 0, d.n});
  return out;
}

void Library::set_dynamic_dir(const fs::path& dir) {
  dyn_dir_ = dir;
  dyn_loaded_ = false;
  dyn_.clear();
  dyn_cache_.reset();
}

// dynamicavatars.dat: a version line, then one line per avatar number; a line starting with 0 is an empty slot.
void Library::load_dynamic() const {
  if (dyn_loaded_) return;
  dyn_loaded_ = true;
  dyn_.clear();
  if (dyn_dir_.empty()) return;
  std::ifstream in(dyn_dir_ / "dynamicavatars.dat", std::ios::binary);
  std::string line;
  if (!in || !std::getline(in, line)) return;
  for (int n = 1; std::getline(in, line); ++n) {
    if (line.empty() || line[0] == '0' || line[0] == '\r') continue;
    const auto av = fox::Fox5::read_avatars(dyn_dir_ / ("DPlayer" + std::to_string(n) + ".fox"));
    if (!av || av->empty()) continue;  // missing, not downloaded, or an older art format the preview cannot draw
    bool sprite = false;
    for (const auto& p : (*av)[0].poses) sprite = sprite || (p.kind == 11 && !p.parts.empty());
    if (!sprite) continue;
    std::string name = (*av)[0].name;
    for (auto& c : name) if (static_cast<unsigned char>(c) < 32) c = ' ';
    dyn_.push_back({n, name.empty() ? "Dynamic Avatar " + std::to_string(n) : name + " (DA " + std::to_string(n) + ")"});
  }
}

std::size_t Library::dynamic_count() const {
  load_dynamic();
  return dyn_.size();
}

const fox::Fox5* Library::open_dynamic(int n) const {
  if (!dyn_cache_ || dyn_cache_->first != n) {
    auto f = fox::Fox5::open(dyn_dir_ / ("DPlayer" + std::to_string(n) + ".fox"));
    if (!f) return nullptr;
    dyn_cache_.emplace(n, std::move(*f));
  }
  return &dyn_cache_->second;
}

const fox::Fox5* Library::open_file(int file_no) const {
  if (!cache_ || cache_->first != file_no) {
    auto f = fox::Fox5::open(root_ / "patches" / "default" / ("species" + std::to_string(file_no) + ".fox"));
    if (!f) return nullptr;
    cache_.emplace(file_no, std::move(*f));
  }
  return &cache_->second;
}

void Library::paint(const fox::Frame& fr, const std::vector<int>& digits, int x0, int y0, Image& out) const {
  std::array<int, 256> part_of;
  part_of.fill(-1);
  for (int p = 0; p < kParts; ++p) part_of[static_cast<std::size_t>(segment_code(static_cast<Part>(p)))] = p;
  for (int y = 0; y < fr.height; ++y) {
    const int oy = y0 + y;
    if (oy < 0 || oy >= out.height) continue;
    for (int x = 0; x < fr.width; ++x) {
      const int ox = x0 + x;
      if (ox < 0 || ox >= out.width) continue;
      const std::uint8_t* px = &fr.pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(fr.width) + static_cast<std::size_t>(x)) * 4];
      const std::uint8_t a = px[0], b = px[1], c = px[2], d = px[3];
      if (a == 0) continue;
      Rgb col{b, c, d};
      if (d == 0) {
        const int p = part_of[c];
        if (c == 255) {
          col = Rgb{0, 0, 0};
        } else if (p >= 0) {
          const int choice = digits[static_cast<std::size_t>(p)];
          const auto& base = base_index_[static_cast<std::size_t>(p)];
          const int bi = choice >= 0 && static_cast<std::size_t>(choice) < base.size() ? base[static_cast<std::size_t>(choice)] : -1;
          col = bi >= 0 ? shade(bi, b) : Rgb{b, b, b};
        } else {
          col = Rgb{b, b, b};
        }
      }
      std::uint8_t* q = &out.bgra[(static_cast<std::size_t>(oy) * static_cast<std::size_t>(out.width) + static_cast<std::size_t>(ox)) * 4];
      q[0] = col.b;
      q[1] = col.g;
      q[2] = col.r;
      q[3] = 255;
    }
  }
}

std::optional<Library::Image> Library::render_sprite(int species, int gender, const std::vector<int>& digits, const DigoEntry* digo, int direction) const {
  if (!palette_ok_ || gender < 0 || gender > 2 || digits.size() < 10 || direction < 0 || direction > 3) return std::nullopt;
  species = resolve_species(species);
  const int file_no = digo && digo->file > 0 && !digo->wings ? digo->file : species + 1;
  const fox::Fox5* f = digo && digo->dynamic > 0 ? open_dynamic(digo->dynamic) : open_file(file_no);
  if (!f) return std::nullopt;
  const std::size_t av_index = digo && digo->wings ? static_cast<std::size_t>(digo->avatar) : 0u;
  if (av_index >= f->avatars().size()) return std::nullopt;
  const fox::Avatar& av = f->avatars()[av_index];
  static const int kDirs[4] = {3, 1, 7, 9};
  const int want_state = 16 + (gender == 1 ? 2 : gender == 0 ? 1 : 4);
  const fox::Pose* pose = nullptr;
  for (int pass = 0; pass < 3 && !pose; ++pass) {
    for (const auto& p : av.poses) {
      if (p.kind != 11 || p.parts.empty()) continue;
      if (pass == 0 && !(p.dir == kDirs[direction] && p.state == want_state)) continue;
      if (pass == 1 && !(p.dir == kDirs[direction] && (p.state >> 4) == 1 && ((p.state & 15) == 0 || (p.state & 15) == (want_state & 15)))) continue;
      if (pass == 2 && p.dir != kDirs[direction]) continue;
      pose = &p;
      break;
    }
  }
  if (!pose) return std::nullopt;
  // Bounding box of everything drawn (shadows are left out).
  struct Item { int frame, x, y; };
  std::vector<Item> items;
  const bool wings_behind = kDirs[direction] == 1 || kDirs[direction] == 3;
  const auto add_part = [&](const fox::Part& part) {
    for (const auto& l : part.layers)
      if (l.type != 0x50 && l.frame >= 0) items.push_back({l.frame, part.x + l.dx, part.y + l.dy});
  };
  if (wings_behind) {
    for (std::size_t i = 1; i < pose->parts.size(); ++i) add_part(pose->parts[i]);
    add_part(pose->parts[0]);
  } else {
    add_part(pose->parts[0]);
    for (std::size_t i = 1; i < pose->parts.size(); ++i) add_part(pose->parts[i]);
  }
  if (items.empty()) return std::nullopt;
  int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
  for (const auto& it : items) {
    x0 = std::min(x0, it.x);
    y0 = std::min(y0, it.y);
    x1 = std::max(x1, it.x + f->width(static_cast<std::size_t>(it.frame)));
    y1 = std::max(y1, it.y + f->height(static_cast<std::size_t>(it.frame)));
  }
  if (x1 <= x0 || y1 <= y0 || x1 - x0 > 600 || y1 - y0 > 600) return std::nullopt;
  Image img;
  img.width = x1 - x0;
  img.height = y1 - y0;
  img.bgra.assign(static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height) * 4, 0);
  for (const auto& it : items) {
    const auto fr = f->frame(static_cast<std::size_t>(it.frame));
    if (fr) paint(*fr, digits, it.x - x0, it.y - y0, img);
  }
  return img;
}

std::optional<Library::Image> Library::render(Kind kind, int species, int gender, const std::vector<int>& digits, const DigoEntry* digo) const {
  if (!palette_ok_ || species < 0 || gender < 0 || gender > 2 || digits.size() < 10) return std::nullopt;
  species = resolve_species(species);
  if (digo && digo->dynamic > 0) {  // a dynamic avatar: its portrait and large figure are poses (kind 4 per gender, kind 3)
    const fox::Fox5* df = open_dynamic(digo->dynamic);
    if (!df || df->avatars().empty()) return std::nullopt;
    const int want_state = gender == 1 ? 2 : gender == 0 ? 1 : 4;
    const fox::Pose* pose = nullptr;
    for (const auto& p : df->avatars()[0].poses) {
      if (p.parts.empty() || p.parts[0].layers.empty()) continue;
      if (kind == Kind::Portrait ? (p.kind == 4 && (p.state == want_state || !pose)) : (p.kind == 3 && !pose)) pose = &p;
    }
    if (!pose) return std::nullopt;
    const int frame = pose->parts[0].layers[0].frame;
    if (frame < 0) return std::nullopt;
    const auto fr = df->frame(static_cast<std::size_t>(frame));
    if (!fr) return std::nullopt;
    Image img;
    img.width = fr->width;
    img.height = fr->height;
    img.bgra.assign(fr->pixels.size(), 0);
    paint(*fr, digits, 0, 0, img);
    return img;
  }
  const int file_no = digo && digo->file > 0 && !digo->wings ? digo->file : species + 1;
  const fox::Fox5* fp = open_file(file_no);
  if (!fp) return std::nullopt;
  const fox::Fox5& f = *fp;
  // Full-body frames are the big ones; three of them (male, female, other) sit six frames after the three 95x95 portraits.
  std::vector<std::size_t> figs, ports;
  for (std::size_t i = 0; i < f.frame_count(); ++i) {
    if (f.width(i) >= 250 && f.height(i) >= 550) figs.push_back(i);
    else if (f.width(i) == 95 && f.height(i) == 95) ports.push_back(i);
  }
  if (figs.empty()) {  // species with a single, differently proportioned full-body picture: take the largest frame
    std::size_t best = 0, area = 0;
    for (std::size_t i = 0; i < f.frame_count(); ++i) {
      const std::size_t a = static_cast<std::size_t>(f.width(i)) * static_cast<std::size_t>(f.height(i));
      if (a > area) { area = a; best = i; }
    }
    if (area < 40000) return std::nullopt;
    figs.push_back(best);
  }
  const std::size_t order = gender == 1 ? 0u : gender == 0 ? 1u : 2u;  // art order is male, female, other
  std::size_t pick;
  if (kind == Kind::Figure) {
    pick = figs.size() >= 3 ? figs[order] : figs[0];
  } else if (figs.size() >= 3 && figs[0] >= 6 && figs[1] == figs[0] + 1) {
    pick = figs[0] - 6 + order;
  } else if (!ports.empty()) {
    pick = ports[std::min(order, ports.size() - 1)];
  } else {
    return std::nullopt;
  }
  const auto fr = f.frame(pick);
  if (!fr) return std::nullopt;
  Image img;
  img.width = fr->width;
  img.height = fr->height;
  img.bgra.assign(fr->pixels.size(), 0);
  paint(*fr, digits, 0, 0, img);
  return img;
}

}  // namespace furn::art
