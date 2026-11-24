#include "fsml.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>

#include "../gdip_dyn.hpp"
#include "../win_util.hpp"
#include "furn/icon_bar.hpp"
#include "furn/tga.hpp"
#include "fsml_script.hpp"
#include "tinyxml/tinyxml.h"

namespace furn::win {

void gdip_fill_round(void* gfx, int x, int y, int w, int h, int r, UINT32 color) {
  auto& g = gdip();
  void* path = nullptr;
  void* brush = nullptr;
  if (g.GdipCreatePath(0, &path) != 0) return;
  const int d = r * 2;
  g.GdipAddPathArcI(path, x, y, d, d, 180, 90);
  g.GdipAddPathArcI(path, x + w - d, y, d, d, 270, 90);
  g.GdipAddPathArcI(path, x + w - d, y + h - d, d, d, 0, 90);
  g.GdipAddPathArcI(path, x, y + h - d, d, d, 90, 90);
  g.GdipClosePathFigure(path);
  if (g.GdipCreateSolidFill(color, &brush) == 0) {
    g.GdipFillPath(gfx, brush, path);
    g.GdipDeleteBrush(brush);
  }
  g.GdipDeletePath(path);
}

void gdip_draw_text(void* gfx, const std::wstring& text, const GpRectF& box, float px, int style, UINT32 color, int halign) {
  auto& g = gdip();
  void *fam = nullptr, *font = nullptr, *fmt = nullptr, *brush = nullptr;
  if (g.GdipCreateFontFamilyFromName(L"Segoe UI", nullptr, &fam) != 0 &&
      g.GdipCreateFontFamilyFromName(L"Arial", nullptr, &fam) != 0)
    return;
  if (g.GdipCreateFont(fam, px, style, kUnitPixel, &font) == 0 && g.GdipCreateStringFormat(0, 0, &fmt) == 0 &&
      g.GdipCreateSolidFill(color, &brush) == 0) {
    g.GdipSetStringFormatAlign(fmt, halign);
    g.GdipSetStringFormatLineAlign(fmt, 1);
    g.GdipDrawString(gfx, text.c_str(), static_cast<int>(text.size()), font, &box, fmt, brush);
  }
  if (brush) g.GdipDeleteBrush(brush);
  if (fmt) g.GdipDeleteStringFormat(fmt);
  if (font) g.GdipDeleteFont(font);
  g.GdipDeleteFontFamily(fam);
}

}  // namespace furn::win

namespace furn::win::fsml {

namespace {
int sat(int n) { return n > 0 ? n : 0; }
constexpr unsigned kMouseL = 0x1, kMouseR = 0x2;
constexpr unsigned kRepeatsPerSecond = 8, kHoverMs = 500;
}  // namespace

Rect rect_union(const Rect& a, const Rect& b) {
  // Empty rectangles don't take part (same rule as the original engine).
  if (a.w <= 0 || a.h <= 0) return b;
  if (b.w <= 0 || b.h <= 0) return a;
  const int x0 = std::min(a.x, b.x), y0 = std::min(a.y, b.y);
  const int x1 = std::max(a.x + a.w, b.x + b.w), y1 = std::max(a.y + a.h, b.y + b.h);
  return {x0, y0, x1 - x0, y1 - y0};
}
Rect rect_intersect(const Rect& a, const Rect& b) {
  const int x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
  const int x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
  return {x0, y0, sat(x1 - x0), sat(y1 - y0)};
}

// ---- attributes -------------------------------------------------------------------------------
const std::string* Attrs::get(std::string_view name) const {
  const auto it = m_.find(name);
  return it == m_.end() ? nullptr : &it->second;
}
std::string Attrs::str(std::string_view name, const std::string& def) const {
  const auto* v = get(name);
  return v ? *v : def;
}
int Attrs::integer(std::string_view name, int def) const {
  const auto* v = get(name);
  return v ? static_cast<int>(std::atol(v->c_str())) : def;
}
void Attrs::set(const std::string& name, const std::string& value) {
  if (value.empty()) m_.erase(name);
  else m_[name] = value;
}

// ---- images ----------------------------------------------------------------------------------
Image::~Image() {
  if (gp && gdip().ok) gdip().GdipDisposeImage(gp);
}

ImagePtr ImageCache::get(const std::string& src) {
  if (src.empty()) return nullptr;
  if (const auto it = cache_.find(src); it != cache_.end()) return it->second;
  auto& g = gdip();
  ImagePtr img;
  if (g.ok) {
    if (src.rfind("gen:", 0) == 0) {  // generated module icon: "gen:<name>\..."
      std::string name = src.substr(4);
      if (const auto bs = name.find('\\'); bs != std::string::npos) name.resize(bs);
      img = std::make_shared<Image>();
      img->w = img->h = 32;
      img->pixels.assign(32u * 32u * 4u, 0);
      void* gfx = nullptr;
      if (g.GdipCreateBitmapFromScan0(32, 32, 128, kPixelFormat32bppPARGB, img->pixels.data(), &img->gp) == 0 &&
          g.GdipGetImageGraphicsContext(img->gp, &gfx) == 0) {
        g.GdipSetSmoothingMode(gfx, 4);
        g.GdipSetTextRenderingHint(gfx, 4);
        gdip_fill_round(gfx, 0, 0, 32, 32, 6, argb(255, default_icon_color(name)));
        gdip_draw_text(gfx, widen(default_icon_letters(name)), {0, 0, 32, 32}, 15.f, 1, argb(255, 0xFFFFFF), 1);
        g.GdipDeleteGraphics(gfx);
      } else {
        img.reset();
      }
    } else {
      const bool absolute = (src.size() > 1 && src[1] == ':') || src.rfind("\\\\", 0) == 0;
      const std::wstring path = absolute ? widen(src) : root_ + L"\\" + widen(src);
      const bool is_tga = src.size() > 4 && _stricmp(src.c_str() + src.size() - 4, ".tga") == 0;
      if (is_tga) {
        std::ifstream in(std::filesystem::path(path), std::ios::binary);
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (const auto dec = decode_tga(bytes)) {
          img = std::make_shared<Image>();
          img->w = dec->w;
          img->h = dec->h;
          img->pixels.resize(dec->rgba.size());
          for (std::size_t i = 0; i + 3 < dec->rgba.size(); i += 4) {  // straight RGBA -> premultiplied BGRA
            const unsigned a = dec->rgba[i + 3];
            img->pixels[i + 0] = static_cast<std::uint8_t>(dec->rgba[i + 2] * a / 255);
            img->pixels[i + 1] = static_cast<std::uint8_t>(dec->rgba[i + 1] * a / 255);
            img->pixels[i + 2] = static_cast<std::uint8_t>(dec->rgba[i + 0] * a / 255);
            img->pixels[i + 3] = static_cast<std::uint8_t>(a);
          }
          if (g.GdipCreateBitmapFromScan0(img->w, img->h, img->w * 4, kPixelFormat32bppPARGB, img->pixels.data(), &img->gp) != 0)
            img.reset();
        }
      } else {
        auto tmp = std::make_shared<Image>();
        UINT w = 0, h = 0;
        if (g.GdipCreateBitmapFromFile(path.c_str(), &tmp->gp) == 0 && g.GdipGetImageWidth(tmp->gp, &w) == 0 &&
            g.GdipGetImageHeight(tmp->gp, &h) == 0) {
          tmp->w = static_cast<int>(w);
          tmp->h = static_cast<int>(h);
          img = tmp;
        }
      }
      if (!img) log("skin: cannot load image " + src);
    }
  }
  cache_[src] = img;
  return img;
}

// ---- canvas -----------------------------------------------------------------------------------
Canvas::Canvas(void* gfx, int ox, int oy, Rect clip) : gfx_(gfx) { stack_.push_back({{ox, oy}, clip}); }

void Canvas::push_viewport(const Rect* vp) {
  const Vp cur = stack_.back();
  if (!vp) {
    stack_.push_back(cur);
    return;
  }
  Vp n;
  n.origin = {cur.origin.x + vp->x, cur.origin.y + vp->y};
  n.clip = rect_intersect({n.origin.x, n.origin.y, vp->w, vp->h}, cur.clip);
  stack_.push_back(n);
}
void Canvas::pop_viewport() {
  if (stack_.size() > 1) stack_.pop_back();
}

bool Canvas::draw_image(const Image& img, Pos src, Pos dst, Size size) {
  if (!img.gp || !gdip().ok) return false;
  const Vp& vp = stack_.back();
  Pos d{dst.x + vp.origin.x, dst.y + vp.origin.y};
  Size sz = size;
  // Clip to the source image and to the viewport (same rules as the original canvas).
  if (src.x < 0) { sz.w = sat(sz.w + src.x); d.x -= src.x; src.x = 0; }
  if (d.x < vp.clip.x) { const int dx = vp.clip.x - d.x; sz.w = sat(sz.w - dx); src.x += dx; d.x = vp.clip.x; }
  if (src.x + sz.w > img.w) sz.w = sat(sz.w - (src.x + sz.w - img.w));
  if (d.x + sz.w > vp.clip.x + vp.clip.w) sz.w = sat(sz.w - (d.x + sz.w - (vp.clip.x + vp.clip.w)));
  if (src.y < 0) { sz.h = sat(sz.h + src.y); d.y -= src.y; src.y = 0; }
  if (d.y < vp.clip.y) { const int dy = vp.clip.y - d.y; sz.h = sat(sz.h - dy); src.y += dy; d.y = vp.clip.y; }
  if (src.y + sz.h > img.h) sz.h = sat(sz.h - (src.y + sz.h - img.h));
  if (d.y + sz.h > vp.clip.y + vp.clip.h) sz.h = sat(sz.h - (d.y + sz.h - (vp.clip.y + vp.clip.h)));
  if (sz.w <= 0 || sz.h <= 0) return true;
  gdip().GdipDrawImageRectRectI(gfx_, img.gp, d.x, d.y, sz.w, sz.h, src.x, src.y, sz.w, sz.h, kUnitPixel, nullptr, nullptr,
                                nullptr);
  return true;
}

// ---- common element base ---------------------------------------------------------------------
namespace {

class Node : public Elem {
 public:
  explicit Node(Env* env) : env_(env) {}
  [[nodiscard]] Rect rect() const override { return rect_; }
  [[nodiscard]] const std::string* attr(const std::string& n) const override { return attrs_.get(n); }
  [[nodiscard]] bool visible() const override { return visible_; }
  void set_parent(Elem* p) override { parent_ = p; }

  void set_attr(const std::string& name, const std::string& value) override {
    attrs_.set(name, value);
    if (name == "visible") visible_ = value != "no";
    calc_rect();
    if (parent_) parent_->on_invalidate(this);
  }

 protected:
  virtual void calc_rect() = 0;
  int call(const char* event, std::initializer_list<Arg> args) {
    const std::string* h = attrs_.get(event);
    if (!h || h->empty() || !env_ || !env_->script) return 0;
    return env_->script->call(this, h->c_str(), args);
  }
  void copy_to(Node& n) const {
    n.env_ = env_;
    n.visible_ = visible_;
    n.rect_ = rect_;
    n.origin_ = origin_;
    n.attrs_ = attrs_;
  }

  Env* env_;
  Elem* parent_ = nullptr;
  Attrs attrs_;
  bool visible_ = true;
  Rect rect_;
  Pos origin_;
  unsigned flags_ = 0;
};

// ---- image and button ----------------------------------------------------------------------
class Leaf final : public Node {
 public:
  Leaf(Env* env, Type t) : Node(env), type_(t) {}
  [[nodiscard]] Type type() const override { return type_; }

  Elem* find(const std::string& id, Type t = Type::Any) override {
    if ((t == Type::Any || t == type_) && attrs_.str("id") == id) return this;
    return nullptr;
  }
  [[nodiscard]] ElemPtr clone() const override {
    auto e = std::make_shared<Leaf>(env_, type_);
    copy_to(*e);
    return e;
  }

  void draw(Canvas& canvas) override {
    if (!visible_) return;
    const auto img = image();
    if (!img) return;
    Pos src = origin_;
    if (type_ == Type::Button) {
      const std::string st = attrs_.str("state");
      if (st == "over") src.x += rect_.w;
      else if (st == "down") src.x += 2 * rect_.w;
    }
    canvas.draw_image(*img, src, {0, 0}, {rect_.w, rect_.h});
  }

  void on_tick(unsigned dt) override { call("onTick", {Arg::Int(static_cast<long>(dt))}); }
  void on_mod_state(unsigned mod, long st) override { call("onModState", {Arg::Int(static_cast<long>(mod)), Arg::Int(st)}); }
  void on_mouse_over(Pos p) override {
    call("onMouseOver", {Arg::At(p)});
    if (type_ == Type::Button) set_state("over");
  }
  void on_mouse_move(Pos a, Pos b) override { call("onMouseMove", {Arg::At(a), Arg::At(b)}); }
  void on_mouse_hover(Pos p) override {
    call("onMouseHover", {Arg::At(p)});
    if (const auto* tip = attrs_.get("tip"); tip && parent_) parent_->on_show_tip(*tip);
  }
  void on_mouse_out(Pos p) override {
    call("onMouseOut", {Arg::At(p)});
    if (parent_) parent_->on_hide_tip();
    if (type_ == Type::Button) set_state("up");
  }
  void on_mouse_down(Pos p, unsigned repeat) override {
    call("onMouseDown", {Arg::At(p), Arg::Int(static_cast<long>(repeat))});
    flags_ |= kMouseL;
    if (type_ == Type::Button) set_state("down");
  }
  void on_mouse_up(Pos p) override {
    call("onMouseUp", {Arg::At(p)});
    if (flags_ & kMouseL) call("onMouseClick", {Arg::At(p)});
    flags_ &= ~kMouseL;
    if (type_ == Type::Button) set_state("over");
  }
  void on_mouse_rdown(Pos p, unsigned repeat) override {
    call("onMouseRDown", {Arg::At(p), Arg::Int(static_cast<long>(repeat))});
    flags_ |= kMouseR;
  }
  void on_mouse_rup(Pos p) override {
    call("onMouseRUp", {Arg::At(p)});
    if (flags_ & kMouseR) call("onMouseRClick", {Arg::At(p)});
    flags_ &= ~kMouseR;
  }
  void on_dbl_click(Pos p) override { call("onMouseDblClick", {Arg::At(p)}); }
  void on_wheel(Pos p, int dir) override { call("onMouseWheel", {Arg::At(p), Arg::Int(dir)}); }

 protected:
  void calc_rect() override {
    rect_.x = attrs_.integer("x");
    rect_.y = attrs_.integer("y");
    const bool has_w = attrs_.has("width"), has_h = attrs_.has("height");
    rect_.w = has_w ? attrs_.integer("width") : 0;
    rect_.h = has_h ? attrs_.integer("height") : 0;
    if (!has_w || !has_h) {
      if (const auto img = image()) {
        // Button images hold three states side by side.
        if (!has_w) rect_.w = type_ == Type::Button ? img->w / 3 : img->w;
        if (!has_h) rect_.h = img->h;
      }
    }
    rect_.w = sat(rect_.w);
    rect_.h = sat(rect_.h);
    origin_ = {attrs_.integer("scrollX"), attrs_.integer("scrollY")};
  }

 private:
  ImagePtr image() const {
    const auto* src = attrs_.get("src");
    return (src && env_ && env_->images) ? env_->images->get(*src) : nullptr;
  }
  void set_state(const char* st) {
    attrs_.set("state", st);
    if (parent_) parent_->on_invalidate(this);
  }
  Type type_;
};

// ---- frame -----------------------------------------------------------------------------------
class Frame final : public Node {
 public:
  explicit Frame(Env* env) : Node(env) {}
  [[nodiscard]] Type type() const override { return Type::Frame; }

  Elem* find(const std::string& id, Type t = Type::Any) override {
    if ((t == Type::Any || t == Type::Frame) && attrs_.str("id") == id) return this;
    for (auto& c : children_)
      if (Elem* f = c->find(id, t)) return f;
    return nullptr;
  }
  bool add_child(ElemPtr child, Elem* before = nullptr) override {
    switch (child->type()) {
      case Type::Button: case Type::Frame: case Type::Image: case Type::Template: break;
      default: return false;
    }
    auto pos = children_.end();
    if (before)
      pos = std::find_if(children_.begin(), children_.end(), [&](const ElemPtr& c) { return c.get() == before; });
    children_.insert(pos, child);
    child->set_parent(this);
    calc_rect();
    if (parent_) parent_->on_invalidate(this);
    return true;
  }
  bool construct(const std::string& id) override {
    for (auto& c : children_)
      if (c->construct(id)) return true;
    return false;
  }
  [[nodiscard]] ElemPtr clone() const override {
    auto e = std::make_shared<Frame>(env_);
    copy_to(*e);
    for (const auto& c : children_) {
      e->children_.push_back(c->clone());
      e->children_.back()->set_parent(e.get());
    }
    return e;
  }

  void draw(Canvas& canvas) override {
    if (!visible_) return;
    for (auto& c : children_) {
      Rect r = c->rect();
      r.x += origin_.x;
      r.y += origin_.y;
      canvas.push_viewport(&r);
      if (c->visible()) c->draw(canvas);
      canvas.pop_viewport();
    }
  }

  void on_tick(unsigned dt) override {
    if (call("onTick", {Arg::Int(static_cast<long>(dt))})) return;
    for (auto& c : children_) c->on_tick(dt);
  }
  void on_mod_state(unsigned mod, long st) override {
    if (call("onModState", {Arg::Int(static_cast<long>(mod)), Arg::Int(st)})) return;
    for (auto& c : children_) c->on_mod_state(mod, st);
  }
  void on_mouse_over(Pos p) override { call("onMouseOver", {Arg::At(p)}); }
  void on_mouse_move(Pos from, Pos to) override {
    Elem* target = child_from_point(to);
    if (!call("onMouseMove", {Arg::At(from), Arg::At(to)})) {
      if (target != target_) {
        if (target_) target_->on_mouse_out(to_child(target_, to));
        if (target) target->on_mouse_over(to_child(target, to));
      }
      if (target) target->on_mouse_move(to_child(target, from), to_child(target, to));
    }
    target_ = target;
  }
  void on_mouse_hover(Pos p) override {
    if (const auto* tip = attrs_.get("tip"); tip && parent_) parent_->on_show_tip(*tip);
    if (!call("onMouseHover", {Arg::At(p)}) && target_) target_->on_mouse_hover(to_child(target_, p));
  }
  void on_mouse_out(Pos p) override {
    if (parent_) parent_->on_hide_tip();
    if (!call("onMouseOut", {Arg::At(p)}) && target_) target_->on_mouse_out(to_child(target_, p));
    target_ = nullptr;
  }
  void on_mouse_down(Pos p, unsigned repeat) override {
    if (!call("onMouseDown", {Arg::At(p), Arg::Int(static_cast<long>(repeat))}) && target_)
      target_->on_mouse_down(to_child(target_, p), repeat);
    flags_ |= kMouseL;
  }
  void on_mouse_up(Pos p) override {
    if (!call("onMouseUp", {Arg::At(p)})) {
      if (flags_ & kMouseL) call("onMouseClick", {Arg::At(p)});
      if (target_) target_->on_mouse_up(to_child(target_, p));
    } else if (flags_ & kMouseL) {
      call("onMouseClick", {Arg::At(p)});
    }
    flags_ &= ~kMouseL;
  }
  void on_mouse_rdown(Pos p, unsigned repeat) override {
    if (!call("onMouseRDown", {Arg::At(p), Arg::Int(static_cast<long>(repeat))}) && target_)
      target_->on_mouse_rdown(to_child(target_, p), repeat);
    flags_ |= kMouseR;
  }
  void on_mouse_rup(Pos p) override {
    if (!call("onMouseRUp", {Arg::At(p)})) {
      if (flags_ & kMouseR) call("onMouseRClick", {Arg::At(p)});
      if (target_) target_->on_mouse_rup(to_child(target_, p));
    } else if (flags_ & kMouseR) {
      call("onMouseRClick", {Arg::At(p)});
    }
    flags_ &= ~kMouseR;
  }
  void on_dbl_click(Pos p) override {
    if (!call("onMouseDblClick", {Arg::At(p)}) && target_) target_->on_dbl_click(to_child(target_, p));
    flags_ &= ~kMouseL;
  }
  void on_wheel(Pos p, int dir) override {
    if (!call("onMouseWheel", {Arg::At(p), Arg::Int(dir)}) && target_) target_->on_wheel(p, dir);
  }
  void on_invalidate(Elem*) override {
    calc_rect();
    if (parent_) parent_->on_invalidate(this);
  }
  void on_show_tip(const std::string& t) override { if (parent_) parent_->on_show_tip(t); }
  void on_hide_tip() override { if (parent_) parent_->on_hide_tip(); }

 protected:
  void calc_rect() override {
    Rect full{};
    if (!children_.empty()) {
      full = children_.front()->rect();
      for (std::size_t i = 1; i < children_.size(); ++i) full = rect_union(full, children_[i]->rect());
    }
    rect_.x = attrs_.integer("x");
    rect_.y = attrs_.integer("y");
    rect_.w = attrs_.has("width") ? sat(attrs_.integer("width")) : full.w;
    rect_.h = attrs_.has("height") ? sat(attrs_.integer("height")) : full.h;
    origin_ = {-full.x - attrs_.integer("scrollX"), -full.y - attrs_.integer("scrollY")};
  }

 private:
  Elem* child_from_point(Pos p) {
    const Pos q{p.x - origin_.x, p.y - origin_.y};
    for (auto it = children_.rbegin(); it != children_.rend(); ++it)
      if ((*it)->rect().contains(q) && (*it)->visible()) return it->get();
    return nullptr;
  }
  [[nodiscard]] Pos to_child(const Elem* child, Pos p) const {
    const Rect r = child->rect();
    return {p.x - origin_.x - r.x, p.y - origin_.y - r.y};
  }

  std::vector<ElemPtr> children_;
  Elem* target_ = nullptr;
};

// ---- template --------------------------------------------------------------------------------
class Template final : public Elem {
 public:
  explicit Template(Env* env) : env_(env) {}
  [[nodiscard]] Type type() const override { return Type::Template; }
  void set_attr(const std::string& n, const std::string& v) override { attrs_.set(n, v); }
  [[nodiscard]] const std::string* attr(const std::string& n) const override { return attrs_.get(n); }
  void set_parent(Elem* p) override { parent_ = p; }
  bool add_child(ElemPtr child, Elem*) override {
    switch (child->type()) {
      case Type::Button: case Type::Frame: case Type::Image: case Type::Template: break;
      default: return false;
    }
    children_.push_back(std::move(child));
    return true;
  }
  bool construct(const std::string& id) override {
    if (attrs_.str("id") != id || !parent_) return false;
    for (auto& c : children_) {
      ElemPtr cloned = c->clone();
      if (parent_->add_child(cloned, this) && env_ && env_->script) env_->script->push_constructed(cloned.get());
    }
    return true;
  }
  [[nodiscard]] ElemPtr clone() const override {
    auto e = std::make_shared<Template>(env_);
    e->attrs_ = attrs_;
    for (const auto& c : children_) e->children_.push_back(c->clone());
    return e;
  }

 private:
  Env* env_;
  Elem* parent_ = nullptr;
  Attrs attrs_;
  std::vector<ElemPtr> children_;
};

ElemPtr build_element(const TiXmlElement* node, Env* env) {
  const std::string name = node->Value();
  ElemPtr e;
  if (name == "image") e = std::make_shared<Leaf>(env, Type::Image);
  else if (name == "button") e = std::make_shared<Leaf>(env, Type::Button);
  else if (name == "frame") e = std::make_shared<Frame>(env);
  else if (name == "template") e = std::make_shared<Template>(env);
  else return nullptr;
  for (const TiXmlAttribute* a = node->FirstAttribute(); a; a = a->Next()) e->set_attr(a->Name(), a->Value());
  for (const TiXmlElement* c = node->FirstChildElement(); c; c = c->NextSiblingElement())
    if (ElemPtr child = build_element(c, env)) e->add_child(child);
  return e;
}

}  // namespace

// ---- skin root -------------------------------------------------------------------------------
Skin::Skin(const std::wstring& skin_dir, SkinHost& host) : host_(host) {
  images_ = std::make_unique<ImageCache>(skin_dir);
  env_.images = images_.get();
  env_.host = &host;

  const std::filesystem::path dir(skin_dir);
  TiXmlDocument doc((dir / L"skin.xml").string().c_str());
  if (!doc.LoadFile()) throw std::runtime_error("cannot load " + narrow((dir / L"skin.xml").native()));
  const TiXmlElement* root = doc.FirstChildElement("skin");
  if (!root) throw std::runtime_error("skin.xml has no <skin> element");
  for (const TiXmlAttribute* a = root->FirstAttribute(); a; a = a->Next()) attrs_.set(a->Name(), a->Value());
  for (const TiXmlElement* c = root->FirstChildElement(); c; c = c->NextSiblingElement())
    if (ElemPtr child = build_element(c, &env_)) add_child(child);

  // The script is created after the tree so onLoad can look elements up.
  script_ = std::make_unique<Script>(this, host, (dir / L"skin.gm").wstring(), (dir / L"skin.db").wstring());
  env_.script = script_.get();
  if (const auto* on_load = attrs_.get("onLoad")) script_->call(this, on_load->c_str());
  dirty_ = true;
}

Skin::~Skin() {
  env_.script = nullptr;  // elements must not call into a dying script
  script_.reset();
}

Rect Skin::rect() const { return bounds(); }

bool Skin::add_child(ElemPtr child, Elem* before) {
  switch (child->type()) {
    case Type::Button: case Type::Frame: case Type::Image: case Type::Template: break;
    default: return false;
  }
  Component comp{child, child->rect()};
  auto pos = children_.end();
  if (before)
    pos = std::find_if(children_.begin(), children_.end(), [&](const Component& c) { return c.elem.get() == before; });
  children_.insert(pos, comp);
  child->set_parent(this);
  return true;
}

Elem* Skin::find(const std::string& id, Type t) {
  if ((t == Type::Any || t == Type::Skin) && attrs_.str("id") == id) return this;
  for (auto& c : children_)
    if (Elem* f = c.elem->find(id, t)) return f;
  return nullptr;
}

bool Skin::construct(const std::string& id) {
  for (auto& c : children_)
    if (c.elem->construct(id)) return true;
  return false;
}

Rect Skin::bounds() const {
  bool first = true;
  Rect out{};
  for (const auto& c : children_) {
    if (!c.elem->visible() || c.rect.w <= 0 || c.rect.h <= 0) continue;
    out = first ? c.rect : rect_union(out, c.rect);
    first = false;
  }
  return out;
}

void Skin::paint(Canvas& canvas) {
  if (!visible()) return;
  for (auto& c : children_) {
    if (!c.elem->visible()) continue;
    canvas.push_viewport(&c.rect);
    c.elem->draw(canvas);
    canvas.pop_viewport();
  }
}

void Skin::on_invalidate(Elem* from) {
  for (auto& c : children_) {
    if (c.elem.get() == from) {
      c.rect = c.elem->rect();
      break;
    }
  }
  dirty_ = true;
  host_.invalidate();
}

void Skin::on_show_tip(const std::string& tip) { host_.show_tip(tip, mouse_.pos); }
void Skin::on_hide_tip() { host_.hide_tip(); }

Elem* Skin::child_from_point(Pos p) {
  for (auto it = children_.rbegin(); it != children_.rend(); ++it)
    if (it->rect.contains(p) && it->elem->visible()) return it->elem.get();
  return nullptr;
}

Pos Skin::to_child(const Elem* child, Pos p) {
  const Rect r = child->rect();
  return {p.x - r.x, p.y - r.y};
}

bool Skin::hit(Pos p) const {
  for (auto it = children_.rbegin(); it != children_.rend(); ++it)
    if (it->rect.contains(p) && it->elem->visible()) return true;
  return false;
}

void Skin::mod_state(unsigned mod, long state) {
  const auto* h = attrs_.get("onModState");
  if (h && script_ && script_->call(this, h->c_str(), {Arg::Int(static_cast<long>(mod)), Arg::Int(state)})) return;
  for (auto& c : children_) c.elem->on_mod_state(mod, state);
}

void Skin::tick(unsigned dt) {
  if (!script_) return;
  script_->tick(dt);
  const auto* h = attrs_.get("onTick");
  if (!(h && script_->call(this, h->c_str(), {Arg::Int(static_cast<long>(dt))}))) {
    for (auto& c : children_) c.elem->on_tick(dt);
  }
  if (mouse_.flags & (kMouseL | kMouseR)) {  // auto-repeat while a button is held
    if (dt >= mouse_.repeat_unwind) {
      mouse_.repeat_unwind = 1000 / kRepeatsPerSecond;
      if (mouse_.flags & kMouseL) {
        ++mouse_.rep_l;
        const auto* d = attrs_.get("onMouseDown");
        if (!(d && script_->call(this, d->c_str(), {Arg::At(mouse_.pos), Arg::Int(static_cast<long>(mouse_.rep_l))})) && mouse_.target)
          mouse_.target->on_mouse_down(to_child(mouse_.target, mouse_.pos), mouse_.rep_l);
      }
      if (mouse_.flags & kMouseR) {
        ++mouse_.rep_r;
        const auto* d = attrs_.get("onMouseRDown");
        if (!(d && script_->call(this, d->c_str(), {Arg::At(mouse_.pos), Arg::Int(static_cast<long>(mouse_.rep_r))})) && mouse_.target)
          mouse_.target->on_mouse_rdown(to_child(mouse_.target, mouse_.pos), mouse_.rep_r);
      }
    } else {
      mouse_.repeat_unwind -= dt;
    }
  } else if (!mouse_.flags && mouse_.hover_time) {
    if (dt >= mouse_.hover_time) {
      mouse_.hover_time = 0;
      const auto* d = attrs_.get("onMouseHover");
      if (!(d && script_->call(this, d->c_str(), {Arg::At(mouse_.pos)})) && mouse_.target)
        mouse_.target->on_mouse_hover(to_child(mouse_.target, mouse_.pos));
    } else {
      mouse_.hover_time -= dt;
    }
  }
}

bool Skin::mouse_move(Pos pt) {
  Elem* target = child_from_point(pt);
  const auto* h = attrs_.get("onMouseMove");
  if (!(h && script_ && script_->call(this, h->c_str(), {Arg::At(mouse_.pos), Arg::At(pt)}))) {
    if (mouse_.target != target) {
      if (mouse_.target) mouse_.target->on_mouse_out(to_child(mouse_.target, pt));
      if (target) target->on_mouse_over(to_child(target, pt));
    }
    if (target) target->on_mouse_move(to_child(target, mouse_.pos), to_child(target, pt));
  }
  mouse_.pos = pt;
  mouse_.target = target;
  mouse_.hover_time = kHoverMs;
  return target != nullptr;
}

bool Skin::mouse_down(Pos pt, bool right) {
  if (pt != mouse_.pos) mouse_move(pt);
  const char* ev = right ? "onMouseRDown" : "onMouseDown";
  const auto* h = attrs_.get(ev);
  if (!(h && script_ && script_->call(this, h->c_str(), {Arg::At(pt)})) && mouse_.target) {
    if (right) mouse_.target->on_mouse_rdown(to_child(mouse_.target, pt), 0);
    else mouse_.target->on_mouse_down(to_child(mouse_.target, pt), 0);
  }
  mouse_.flags |= right ? kMouseR : kMouseL;
  mouse_.hover_time = kHoverMs;
  (right ? mouse_.rep_r : mouse_.rep_l) = 0;
  return mouse_.target != nullptr;
}

bool Skin::mouse_up(Pos pt, bool right) {
  if (pt != mouse_.pos) mouse_move(pt);
  const unsigned flag = right ? kMouseR : kMouseL;
  const auto* up = attrs_.get(right ? "onMouseRUp" : "onMouseUp");
  const auto* click = attrs_.get(right ? "onMouseRClick" : "onMouseClick");
  const bool consumed = up && script_ && script_->call(this, up->c_str(), {Arg::At(pt)});
  if (!consumed && (mouse_.flags & flag) && click && script_) script_->call(this, click->c_str(), {Arg::At(pt)});
  if (consumed && (mouse_.flags & flag) && click && script_) script_->call(this, click->c_str(), {Arg::At(pt)});
  if (!consumed && mouse_.target) {
    if (right) mouse_.target->on_mouse_rup(to_child(mouse_.target, pt));
    else mouse_.target->on_mouse_up(to_child(mouse_.target, pt));
  }
  mouse_.flags &= ~flag;
  mouse_.hover_time = kHoverMs;
  return mouse_.target != nullptr;
}

bool Skin::mouse_dblclick(Pos pt) {
  if (pt != mouse_.pos) mouse_move(pt);
  const auto* h = attrs_.get("onMouseDblClick");
  if (!(h && script_ && script_->call(this, h->c_str(), {Arg::At(pt)})) && mouse_.target)
    mouse_.target->on_dbl_click(to_child(mouse_.target, pt));
  mouse_.flags &= ~kMouseL;
  mouse_.hover_time = kHoverMs;
  return mouse_.target != nullptr;
}

bool Skin::mouse_wheel(Pos pt, int delta) {
  if (pt != mouse_.pos) mouse_move(pt);
  mouse_.wheel_delta += delta;
  const int dir = mouse_.wheel_delta > 0 ? 1 : -1;
  while (mouse_.wheel_delta / 120) {
    const auto* h = attrs_.get("onMouseWheel");
    if (!(h && script_ && script_->call(this, h->c_str(), {Arg::At(pt), Arg::Int(dir)})) && mouse_.target)
      mouse_.target->on_wheel(to_child(mouse_.target, pt), dir);
    mouse_.wheel_delta -= dir > 0 ? 120 : -120;
  }
  mouse_.hover_time = kHoverMs;
  return mouse_.target != nullptr;
}

}  // namespace furn::win::fsml
