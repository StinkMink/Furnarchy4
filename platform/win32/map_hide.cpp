#include "map_hide.hpp"

namespace furn::win {

namespace {
constexpr int kMax = 300;  // the client allocates at most 300 columns of 300 tiles
bool rd(const void* p, void* out, SIZE_T n) {
  SIZE_T got = 0;
  return ReadProcessMemory(GetCurrentProcess(), p, out, n, &got) && got == n;
}
bool wr(void* p, const void* in, SIZE_T n) {
  SIZE_T got = 0;
  return WriteProcessMemory(GetCurrentProcess(), p, in, n, &got) && got == n;
}
void* at(std::uint32_t a) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(a)); }
}  // namespace

bool MapHide::dims(int& c, int& r) const {
  std::int32_t cc = 0, rr = 0;
  if (!rd(at(a_.cols), &cc, 4) || !rd(at(a_.rows), &rr, 4)) return false;
  if (cc < 1 || cc > 2000 || rr < 1 || rr > 2000) return false;
  c = cc;
  r = rr;
  return true;
}

void MapHide::refresh() const {
  // The client redraws only dirty areas, so changed tiles stay on screen until the view is marked dirty.
  if (a_.refresh_fn) {
    using Fn = void(__attribute__((fastcall)) *)(int, int);
    reinterpret_cast<Fn>(static_cast<std::uintptr_t>(a_.refresh_fn))(0, 0);
  }
  if (a_.invalidate_fn) reinterpret_cast<void (*)()>(static_cast<std::uintptr_t>(a_.invalidate_fn))();
}

bool MapHide::set(Layer& l, std::uint32_t rows_addr, bool show, unsigned step, std::string* why) {
  auto fail = [&](const char* m) { if (why) *why = m; return false; };
  if (!rows_addr) return fail("this client has no address for that layer");
  if (show) {
    if (l.hidden) {
      put_back(l, rows_addr);
      refresh();
    }
    l.hidden = false;
    return true;
  }
  if (l.hidden) return true;
  l.step = step;
  int c = 0, r = 0;
  if (!dims(c, r)) return fail("no dream is loaded yet");
  l.cols = c;
  l.rows = r;
  l.blank = 0;  // the client starts every cell at 0 = nothing placed
  l.saved.assign(static_cast<std::size_t>(kMax) * kMax, 0);
  l.have.assign(static_cast<std::size_t>(kMax) * kMax, 0);
  l.hidden = true;
  reblank(l, rows_addr);
  refresh();
  return true;
}

// Visit every column the client has allocated. Dimensions can be reported either way round, so cover both.
bool MapHide::reblank(Layer& l, std::uint32_t rows_addr) {
  bool any = false;
  const int n = std::min(kMax, std::max(l.cols, l.rows));
  for (int x = 0; x < n; ++x) {
    std::uint32_t colp = 0;
    if (!rd(at(rows_addr + l.step * static_cast<unsigned>(x)), &colp, 4) || !colp) continue;
    std::uint16_t col[kMax];
    if (!rd(at(colp), col, sizeof col)) continue;
    bool dirty = false;
    for (int y = 0; y < n; ++y) {
      if (col[y] != l.blank) {
        const auto i = static_cast<std::size_t>(x) * kMax + static_cast<std::size_t>(y);
        l.saved[i] = col[y];
        l.have[i] = 1;
        col[y] = l.blank;
        dirty = true;
      }
    }
    if (dirty) { wr(at(colp), col, sizeof col); any = true; }
  }
  return any;
}

void MapHide::put_back(Layer& l, std::uint32_t rows_addr) {
  const int n = std::min(kMax, std::max(l.cols, l.rows));
  for (int x = 0; x < n; ++x) {
    std::uint32_t colp = 0;
    if (!rd(at(rows_addr + l.step * static_cast<unsigned>(x)), &colp, 4) || !colp) continue;
    std::uint16_t col[kMax];
    if (!rd(at(colp), col, sizeof col)) continue;
    bool dirty = false;
    for (int y = 0; y < n; ++y) {
      const auto i = static_cast<std::size_t>(x) * kMax + static_cast<std::size_t>(y);
      if (l.have[i]) {
        col[y] = l.saved[i];
        dirty = true;
      }
    }
    if (dirty) wr(at(colp), col, sizeof col);
  }
  l.saved.clear();
  l.have.clear();
}

void MapHide::tick() {
  if (!floors_.hidden && !walls_.hidden && !walls2_.hidden && !objects_.hidden && !objects2_.hidden) return;
  int c = 0, r = 0;
  if (!dims(c, r)) return;
  bool changed = false;
  for (auto [l, addr] : {std::pair<Layer*, std::uint32_t>{&floors_, a_.floor_rows}, {&walls_, a_.wall_rows}, {&walls2_, a_.wall_rows2}, {&objects_, a_.object_rows}, {&objects2_, a_.object_rows2}}) {
    if (!l->hidden || !addr) continue;
    if (c != l->cols || r != l->rows) {  // new dream: forget the old values
      l->cols = c;
      l->rows = r;
      l->saved.assign(static_cast<std::size_t>(kMax) * kMax, 0);
      l->have.assign(static_cast<std::size_t>(kMax) * kMax, 0);
      changed = true;
    }
    if (reblank(*l, addr)) changed = true;
  }
  if (changed) refresh();
}

void MapHide::restore_all() {
  int c = 0, r = 0;
  if (!dims(c, r)) return;
  if (floors_.hidden && floors_.cols == c && floors_.rows == r) put_back(floors_, a_.floor_rows);
  if (walls_.hidden && walls_.cols == c && walls_.rows == r) put_back(walls_, a_.wall_rows);
  if (walls2_.hidden && walls2_.cols == c && walls2_.rows == r) put_back(walls2_, a_.wall_rows2);
  if (objects2_.hidden && objects2_.cols == c && objects2_.rows == r) put_back(objects2_, a_.object_rows2);
  if (objects_.hidden && objects_.cols == c && objects_.rows == r) put_back(objects_, a_.object_rows);
  floors_.hidden = walls_.hidden = walls2_.hidden = objects_.hidden = objects2_.hidden = false;
  refresh();
}

}  // namespace furn::win
