#pragma once
// Snake, Tetris, Galaga and Missile Command for the Furetro window, plus the high-score table. Pure logic (no Windows), so it is unit tested.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <deque>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mapview::games {

struct Rng {
  std::uint32_t s;
  explicit Rng(std::uint32_t seed = 1) : s(seed ? seed : 1) {}
  std::uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  int below(int n) { return n <= 1 ? 0 : static_cast<int>(next() % static_cast<std::uint32_t>(n)); }
};

enum class Dir { Up, Down, Left, Right };

// ---------------------------------------------------------------- Snake
class Snake {
 public:
  static constexpr int kW = 16, kH = 12;
  struct Cell { int x, y; bool operator==(const Cell& o) const { return x == o.x && y == o.y; } };

  explicit Snake(std::uint32_t seed = 1) : rng_(seed) { reset(); }
  void reset() {
    body_.clear();
    body_.push_back({kW / 2, kH / 2});
    body_.push_back({kW / 2 - 1, kH / 2});
    body_.push_back({kW / 2 - 2, kH / 2});
    dir_ = want_ = Dir::Right;
    score_ = 0;
    alive_ = true;
    place_food();
  }
  void turn(Dir d) { if (d != opposite(dir_)) want_ = d; }
  /// One move. Returns false once the snake has died (wall, itself, or the board is full).
  bool step() {
    if (!alive_) return false;
    dir_ = want_;
    Cell h = body_.front();
    switch (dir_) { case Dir::Up: --h.y; break; case Dir::Down: ++h.y; break; case Dir::Left: --h.x; break; case Dir::Right: ++h.x; break; }
    if (h.x < 0 || h.y < 0 || h.x >= kW || h.y >= kH) return alive_ = false;
    const bool eat = h == food_;
    // the tail cell is free again this turn unless we are growing
    for (std::size_t i = 0; i + (eat ? 0 : 1) < body_.size(); ++i) if (body_[i] == h) return alive_ = false;
    body_.push_front(h);
    if (eat) { score_ += 10; if (!place_food()) alive_ = false; }
    else body_.pop_back();
    return alive_;
  }
  [[nodiscard]] int interval_ms() const { return std::max(70, 150 - (score_ / 10) * 4); }
  [[nodiscard]] int score() const { return score_; }
  [[nodiscard]] bool alive() const { return alive_; }
  [[nodiscard]] const std::deque<Cell>& body() const { return body_; }
  [[nodiscard]] Cell food() const { return food_; }
  [[nodiscard]] Dir dir() const { return dir_; }

 private:
  static Dir opposite(Dir d) { return d == Dir::Up ? Dir::Down : d == Dir::Down ? Dir::Up : d == Dir::Left ? Dir::Right : Dir::Left; }
  bool place_food() {
    std::vector<Cell> free;
    for (int y = 0; y < kH; ++y) for (int x = 0; x < kW; ++x) {
      const Cell c{x, y};
      if (std::find(body_.begin(), body_.end(), c) == body_.end()) free.push_back(c);
    }
    if (free.empty()) return false;
    food_ = free[static_cast<std::size_t>(rng_.below(static_cast<int>(free.size())))];
    return true;
  }
  Rng rng_;
  std::deque<Cell> body_;
  Cell food_{0, 0};
  Dir dir_ = Dir::Right, want_ = Dir::Right;
  int score_ = 0;
  bool alive_ = true;
};

// ---------------------------------------------------------------- Tetris
class Tetris {
 public:
  static constexpr int kW = 10, kH = 20;
  using Cells = std::array<std::pair<int, int>, 4>;  // (x, y) inside the piece's box

  explicit Tetris(std::uint32_t seed = 1) : rng_(seed) { reset(); }
  void reset() {
    board_.fill(0);
    bag_.clear();
    score_ = lines_ = 0;
    over_ = false;
    next_ = draw();
    spawn();
  }

  /// Cells of piece `t` (0..6 = I O T S Z J L) rotated `rot` times clockwise, in a box of `box_size(t)`.
  static Cells shape(int t, int rot) {
    static const Cells base[7] = {
        {{{0, 1}, {1, 1}, {2, 1}, {3, 1}}}, {{{0, 0}, {1, 0}, {0, 1}, {1, 1}}}, {{{1, 0}, {0, 1}, {1, 1}, {2, 1}}},
        {{{1, 0}, {2, 0}, {0, 1}, {1, 1}}}, {{{0, 0}, {1, 0}, {1, 1}, {2, 1}}}, {{{0, 0}, {0, 1}, {1, 1}, {2, 1}}},
        {{{2, 0}, {0, 1}, {1, 1}, {2, 1}}}};
    Cells c = base[t];
    const int n = box_size(t);
    for (int r = 0; r < (rot & 3); ++r) for (auto& p : c) p = {n - 1 - p.second, p.first};
    return c;
  }
  static int box_size(int t) { return t == 0 ? 4 : t == 1 ? 2 : 3; }

  bool left() { return try_move(-1, 0); }
  bool right() { return try_move(1, 0); }
  bool rotate() {
    if (over_) return false;
    const int nr = (rot_ + 1) & 3;
    for (int kick : {0, -1, 1, -2, 2}) {
      if (fits(type_, nr, x_ + kick, y_)) { rot_ = nr; x_ += kick; return true; }
    }
    return false;
  }
  /// Moves down one row (1 point), locking the piece if it can't.
  void soft_drop() {
    if (over_) return;
    if (try_move(0, 1)) ++score_; else lock();
  }
  /// Drops to the bottom (2 points per row) and locks.
  void hard_drop() {
    if (over_) return;
    while (try_move(0, 1)) score_ += 2;
    lock();
  }
  /// Gravity step.
  void tick() {
    if (over_) return;
    if (!try_move(0, 1)) lock();
  }

  [[nodiscard]] int interval_ms() const { return std::max(80, 600 - 50 * level()); }
  [[nodiscard]] int level() const { return lines_ / 10; }
  [[nodiscard]] int lines() const { return lines_; }
  [[nodiscard]] int score() const { return score_; }
  [[nodiscard]] bool over() const { return over_; }
  [[nodiscard]] int cell(int x, int y) const { return board_[static_cast<std::size_t>(y * kW + x)]; }
  [[nodiscard]] int type() const { return type_; }
  [[nodiscard]] int next_type() const { return next_; }
  [[nodiscard]] Cells current() const {
    Cells c = shape(type_, rot_);
    for (auto& p : c) { p.first += x_; p.second += y_; }
    return c;
  }
  /// Where the current piece would land (for the ghost outline).
  [[nodiscard]] Cells ghost() const {
    int y = y_;
    while (fits(type_, rot_, x_, y + 1)) ++y;
    Cells c = shape(type_, rot_);
    for (auto& p : c) { p.first += x_; p.second += y; }
    return c;
  }
  /// Test hook: put a block on the board.
  void set_cell(int x, int y, int v) { board_[static_cast<std::size_t>(y * kW + x)] = static_cast<std::uint8_t>(v); }
  void force_piece(int t) { type_ = t; rot_ = 0; x_ = (kW - box_size(t)) / 2; y_ = 0; }

 private:
  bool fits(int t, int rot, int px, int py) const {
    for (auto p : shape(t, rot)) {
      const int x = p.first + px, y = p.second + py;
      if (x < 0 || x >= kW || y >= kH) return false;
      if (y >= 0 && board_[static_cast<std::size_t>(y * kW + x)]) return false;
    }
    return true;
  }
  bool try_move(int dx, int dy) {
    if (over_ || !fits(type_, rot_, x_ + dx, y_ + dy)) return false;
    x_ += dx; y_ += dy;
    return true;
  }
  int draw() {
    if (bag_.empty()) {
      for (int i = 0; i < 7; ++i) bag_.push_back(i);
      for (int i = 6; i > 0; --i) std::swap(bag_[static_cast<std::size_t>(i)], bag_[static_cast<std::size_t>(rng_.below(i + 1))]);
    }
    const int t = bag_.back();
    bag_.pop_back();
    return t;
  }
  void spawn() {
    force_piece(next_);
    next_ = draw();
    if (!fits(type_, rot_, x_, y_)) over_ = true;
  }
  void lock() {
    for (auto p : current()) if (p.second >= 0) board_[static_cast<std::size_t>(p.second * kW + p.first)] = static_cast<std::uint8_t>(type_ + 1);
    int cleared = 0;
    for (int y = kH - 1; y >= 0;) {
      bool full = true;
      for (int x = 0; x < kW; ++x) if (!board_[static_cast<std::size_t>(y * kW + x)]) { full = false; break; }
      if (!full) { --y; continue; }
      for (int yy = y; yy > 0; --yy) for (int x = 0; x < kW; ++x) board_[static_cast<std::size_t>(yy * kW + x)] = board_[static_cast<std::size_t>((yy - 1) * kW + x)];
      for (int x = 0; x < kW; ++x) board_[static_cast<std::size_t>(x)] = 0;
      ++cleared;
    }
    static const int pts[5] = {0, 100, 300, 500, 800};
    score_ += pts[cleared] * (level() + 1);
    lines_ += cleared;
    spawn();
  }
  Rng rng_;
  std::array<std::uint8_t, kW * kH> board_{};
  std::vector<int> bag_;
  int type_ = 0, rot_ = 0, x_ = 0, y_ = 0, next_ = 0, score_ = 0, lines_ = 0;
  bool over_ = false;
};

// ---------------------------------------------------------------- Galaga
/// A small Galaga: a formation of enemies sways at the top, single ones dive at the ship and shoot. Logical field
/// kW x kH; the view scales it. 4/6 steer (the ship keeps going until 5 stops it), 0 or 8 fires.
class Galaga {
 public:
  static constexpr int kW = 160, kH = 120, kShipY = 110, kCols = 8, kRows = 4;
  struct Enemy { int x = 0, y = 0, row = 0, col = 0; bool alive = true, diving = false, returning = false; int t = 0, dx = 1; };
  struct Shot { int x, y, vy; };

  explicit Galaga(std::uint32_t seed = 1) : rng_(seed) { reset(); }
  void reset() { score_ = 0; wave_ = 1; lives_ = 3; shipx_ = kW / 2; vx_ = 0; pshots_.clear(); eshots_.clear(); invuln_ = 0; ticks_ = 0; over_ = false; spawn_wave(); }
  void move(int dir) { vx_ = dir < 0 ? -1 : dir > 0 ? 1 : 0; }
  void fire() { if (!over_ && pshots_.size() < 2) pshots_.push_back({shipx_, kShipY - 6, -6}); }
  [[nodiscard]] int interval_ms() const { return 40; }
  void step() {
    if (over_) return;
    ++ticks_;
    shipx_ = std::clamp(shipx_ + vx_ * 3, 6, kW - 6);
    if (invuln_ > 0) --invuln_;
    fo_ += fdir_;
    if (fo_ > 18 || fo_ < -18) fdir_ = -fdir_;
    for (auto& e : en_) if (e.alive && !e.diving && !e.returning) { e.x = home_x(e); e.y = home_y(e); }
    // player shots
    for (auto& b : pshots_) {
      b.y += b.vy;
      for (auto& e : en_) {
        if (!e.alive || b.y < -100) continue;
        if (std::abs(e.x - b.x) <= 6 && std::abs(e.y - b.y) <= 6) { e.alive = false; score_ += e.diving ? 100 : 50; b.y = -200; }
      }
    }
    pshots_.erase(std::remove_if(pshots_.begin(), pshots_.end(), [](const Shot& b) { return b.y < -8; }), pshots_.end());
    // dive scheduling
    const int gap = std::max(18, 60 - wave_ * 5);
    if (ticks_ % gap == 0) {
      std::vector<std::size_t> pick;
      for (std::size_t i = 0; i < en_.size(); ++i) if (en_[i].alive && !en_[i].diving && !en_[i].returning) pick.push_back(i);
      if (!pick.empty()) { auto& e = en_[pick[static_cast<std::size_t>(rng_.below(static_cast<int>(pick.size())))]]; e.diving = true; e.t = 0; }
    }
    for (auto& e : en_) {
      if (!e.alive) continue;
      if (e.diving) {
        ++e.t; e.y += 2 + wave_ / 3;
        const int want = shipx_ > e.x ? 1 : -1;
        e.x += (e.t / 10 % 2 == 0) ? want : -want;
        e.x = std::clamp(e.x, 4, kW - 4);
        if (e.y > 40 && e.t % 24 == 0 && rng_.below(100) < 70) eshots_.push_back({e.x, e.y + 4, 3});
        if (e.y > kH + 6) { e.diving = false; e.returning = true; e.y = -8; e.x = home_x(e); }
      } else if (e.returning) {
        e.y += 2; e.x = home_x(e);
        if (e.y >= home_y(e)) { e.returning = false; e.y = home_y(e); }
      }
    }
    for (auto& b : eshots_) b.y += b.vy;
    eshots_.erase(std::remove_if(eshots_.begin(), eshots_.end(), [](const Shot& b) { return b.y > kH + 4; }), eshots_.end());
    if (invuln_ == 0) {
      bool hit = false;
      for (auto& b : eshots_) if (std::abs(b.x - shipx_) <= 5 && std::abs(b.y - kShipY) <= 5) { hit = true; b.y = kH + 100; }
      for (auto& e : en_) if (e.alive && e.diving && std::abs(e.x - shipx_) <= 7 && std::abs(e.y - kShipY) <= 7) { hit = true; e.alive = false; }
      if (hit) { if (--lives_ <= 0) { over_ = true; lives_ = 0; } else { invuln_ = 40; eshots_.clear(); shipx_ = kW / 2; } }
    }
    if (std::none_of(en_.begin(), en_.end(), [](const Enemy& e) { return e.alive; })) { ++wave_; score_ += 200; eshots_.clear(); spawn_wave(); }
  }
  [[nodiscard]] int score() const { return score_; }
  [[nodiscard]] int wave() const { return wave_; }
  [[nodiscard]] int lives() const { return lives_; }
  [[nodiscard]] bool over() const { return over_; }
  [[nodiscard]] int ship_x() const { return shipx_; }
  [[nodiscard]] bool blinking() const { return invuln_ > 0 && (invuln_ / 4) % 2 == 0; }
  [[nodiscard]] const std::vector<Enemy>& enemies() const { return en_; }
  [[nodiscard]] const std::vector<Shot>& player_shots() const { return pshots_; }
  [[nodiscard]] const std::vector<Shot>& enemy_shots() const { return eshots_; }
  std::vector<Enemy>& enemies_mut() { return en_; }  // for tests

 private:
  [[nodiscard]] int home_x(const Enemy& e) const { return 22 + e.col * 16 + fo_; }
  [[nodiscard]] static int home_y(const Enemy& e) { return 14 + e.row * 12; }
  void spawn_wave() {
    en_.clear(); fo_ = 0; fdir_ = 1;
    for (int r = 0; r < kRows; ++r) for (int c = 0; c < kCols; ++c) { Enemy e; e.row = r; e.col = c; e.x = home_x(e); e.y = home_y(e); en_.push_back(e); }
  }
  Rng rng_;
  std::vector<Enemy> en_;
  std::vector<Shot> pshots_, eshots_;
  int score_ = 0, wave_ = 1, lives_ = 3, shipx_ = kW / 2, vx_ = 0, invuln_ = 0, fo_ = 0, fdir_ = 1, ticks_ = 0;
  bool over_ = false;
};

// ---------------------------------------------------------------- Missile Command
/// Defend six cities with three batteries. 4/6/8/5 move the cursor, 0 launches an interceptor from the nearest
/// battery that has ammunition; it detonates at the cursor and the blast destroys incoming missiles.
class MissileCmd {
 public:
  static constexpr int kW = 160, kH = 120, kGround = 110;
  struct Pt { double x, y; };
  struct Missile { Pt from, pos, to; double speed; bool mine; int target = -1; };
  struct Blast { Pt at; double r; bool growing; };

  explicit MissileCmd(std::uint32_t seed = 1) : rng_(seed) { reset(); }
  void reset() {
    score_ = 0; wave_ = 0; over_ = false; cx_ = kW / 2; cy_ = kH / 2;
    for (int i = 0; i < 6; ++i) city_[i] = true;
    missiles_.clear(); blasts_.clear();
    next_wave();
  }
  void cursor(int dx, int dy) { cx_ = std::clamp(cx_ + dx * 4, 0, kW - 1); cy_ = std::clamp(cy_ + dy * 4, 4, kGround - 8); }
  /// Launches an interceptor at the cursor; false if every battery is empty.
  bool fire() {
    if (over_) return false;
    int best = -1, bd = 1 << 30;
    for (int b = 0; b < 3; ++b) { if (ammo_[b] <= 0 || !bat_[b]) continue; const int d = std::abs(battery_x(b) - cx_); if (d < bd) { bd = d; best = b; } }
    if (best < 0) return false;
    --ammo_[best];
    const Pt from{static_cast<double>(battery_x(best)), static_cast<double>(kGround - 4)};
    missiles_.push_back({from, from, {static_cast<double>(cx_), static_cast<double>(cy_)}, 4.0, true});
    return true;
  }
  [[nodiscard]] int interval_ms() const { return 40; }
  void step() {
    if (over_) return;
    // spawn the wave's missiles gradually
    if (to_spawn_ > 0 && --spawn_in_ <= 0) { spawn_enemy(); --to_spawn_; spawn_in_ = std::max(8, 40 - wave_ * 3) + rng_.below(20); }
    for (std::size_t i = 0; i < missiles_.size();) {
      auto& m = missiles_[i];
      const double dx = m.to.x - m.pos.x, dy = m.to.y - m.pos.y, d = std::sqrt(dx * dx + dy * dy);
      if (d <= m.speed) {
        if (m.mine) blasts_.push_back({m.to, 1, true});
        else { blasts_.push_back({m.to, 1, true}); hit_target(m.target); }
        missiles_.erase(missiles_.begin() + static_cast<std::ptrdiff_t>(i));
        continue;
      }
      m.pos.x += dx / d * m.speed; m.pos.y += dy / d * m.speed;
      ++i;
    }
    for (auto& b : blasts_) { if (b.growing) { b.r += 1.0; if (b.r >= 14) b.growing = false; } else b.r -= 0.6; }
    blasts_.erase(std::remove_if(blasts_.begin(), blasts_.end(), [](const Blast& b) { return b.r <= 0; }), blasts_.end());
    // blasts destroy incoming missiles
    for (std::size_t i = 0; i < missiles_.size();) {
      const auto& m = missiles_[i];
      bool dead = false;
      if (!m.mine) for (const auto& b : blasts_) { const double dx = b.at.x - m.pos.x, dy = b.at.y - m.pos.y; if (dx * dx + dy * dy <= b.r * b.r) { dead = true; break; } }
      if (dead) { score_ += 25; blasts_.push_back({missiles_[i].pos, 1, true}); missiles_.erase(missiles_.begin() + static_cast<std::ptrdiff_t>(i)); }
      else ++i;
    }
    if (std::none_of(city_, city_ + 6, [](bool c) { return c; })) { over_ = true; return; }
    if (to_spawn_ == 0 && blasts_.empty() && std::none_of(missiles_.begin(), missiles_.end(), [](const Missile& m) { return !m.mine; })) {
      for (int i = 0; i < 6; ++i) if (city_[i]) score_ += 100;
      for (int b = 0; b < 3; ++b) if (bat_[b]) score_ += 5 * ammo_[b];
      next_wave();
    }
  }
  [[nodiscard]] int score() const { return score_; }
  [[nodiscard]] int wave() const { return wave_; }
  [[nodiscard]] bool over() const { return over_; }
  [[nodiscard]] int cx() const { return cx_; }
  [[nodiscard]] int cy() const { return cy_; }
  [[nodiscard]] bool city(int i) const { return city_[i]; }
  [[nodiscard]] bool battery(int i) const { return bat_[i]; }
  [[nodiscard]] int ammo(int i) const { return ammo_[i]; }
  [[nodiscard]] static int city_x(int i) { return 30 + i * 18 + (i >= 3 ? 24 : 0); }  // three left of the middle battery, three right
  [[nodiscard]] static int battery_x(int b) { return b == 0 ? 8 : b == 1 ? kW / 2 : kW - 8; }
  [[nodiscard]] const std::vector<Missile>& missiles() const { return missiles_; }
  [[nodiscard]] const std::vector<Blast>& blasts() const { return blasts_; }
  void add_incoming(Pt from, Pt to, double speed, int target = -1) { missiles_.push_back({from, from, to, speed, false, target}); }  // for tests
  void kill_cities(int n) { for (int i = 0; i < n && i < 6; ++i) city_[i] = false; }                         // for tests
  void clear_spawns() { to_spawn_ = 0; }                                                                       // for tests

 private:
  void next_wave() {
    ++wave_;
    to_spawn_ = 6 + 2 * wave_; spawn_in_ = 20;
    for (int b = 0; b < 3; ++b) { bat_[b] = true; ammo_[b] = 10; }
  }
  void spawn_enemy() {
    // targets: any surviving city or battery (indices 0-5 cities, 6-8 batteries)
    std::vector<int> t;
    for (int i = 0; i < 6; ++i) if (city_[i]) t.push_back(i);
    for (int b = 0; b < 3; ++b) if (bat_[b]) t.push_back(6 + b);
    if (t.empty()) return;
    const int tg = t[static_cast<std::size_t>(rng_.below(static_cast<int>(t.size())))];
    const double tx = tg < 6 ? city_x(tg) : battery_x(tg - 6);
    const Pt from{static_cast<double>(rng_.below(kW)), 0};
    missiles_.push_back({from, from, {tx, static_cast<double>(kGround - 2)}, 0.7 + 0.12 * wave_, false, tg});
  }
  void hit_target(int tg) { if (tg >= 0 && tg < 6) city_[tg] = false; else if (tg >= 6) { bat_[tg - 6] = false; ammo_[tg - 6] = 0; } }
  Rng rng_;
  std::vector<Missile> missiles_;
  std::vector<Blast> blasts_;
  bool city_[6]{}, bat_[3]{};
  int ammo_[3]{}, score_ = 0, wave_ = 0, cx_ = 80, cy_ = 60, to_spawn_ = 0, spawn_in_ = 0;
  bool over_ = false;
};

// ---------------------------------------------------------------- High scores
/// Best five scores per game, kept as "game=score,score,..." lines.
class HighScores {
 public:
  static constexpr std::size_t kKeep = 5;
  /// Records a score; returns its rank (1 = best), or 0 if it didn't make the table (or was 0).
  int add(const std::string& game, int score) {
    if (score <= 0) return 0;
    auto& v = t_[game];
    v.push_back(score);
    std::stable_sort(v.begin(), v.end(), [](int a, int b) { return a > b; });
    int rank = 0;
    for (std::size_t i = 0; i < v.size(); ++i) if (v[i] == score) { rank = static_cast<int>(i) + 1; break; }
    if (v.size() > kKeep) v.resize(kKeep);
    return rank <= static_cast<int>(kKeep) ? rank : 0;
  }
  [[nodiscard]] int best(const std::string& game) const {
    const auto it = t_.find(game);
    return it == t_.end() || it->second.empty() ? 0 : it->second.front();
  }
  [[nodiscard]] std::vector<int> list(const std::string& game) const {
    const auto it = t_.find(game);
    return it == t_.end() ? std::vector<int>{} : it->second;
  }
  [[nodiscard]] std::string serialize() const {
    std::ostringstream o;
    for (const auto& [g, v] : t_) {
      o << g << '=';
      for (std::size_t i = 0; i < v.size(); ++i) o << (i ? "," : "") << v[i];
      o << '\n';
    }
    return o.str();
  }
  void parse(std::string_view text) {
    t_.clear();
    std::istringstream in{std::string(text)};
    for (std::string l; std::getline(in, l);) {
      const auto eq = l.find('=');
      if (eq == std::string::npos || eq == 0) continue;
      auto& v = t_[l.substr(0, eq)];
      std::istringstream nums(l.substr(eq + 1));
      for (std::string n; std::getline(nums, n, ',');) { const int s = std::atoi(n.c_str()); if (s > 0) v.push_back(s); }
      std::stable_sort(v.begin(), v.end(), [](int a, int b) { return a > b; });
      if (v.size() > kKeep) v.resize(kKeep);
    }
  }

 private:
  std::map<std::string, std::vector<int>> t_;
};

}  // namespace mapview::games
