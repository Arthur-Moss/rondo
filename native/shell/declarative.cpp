#include "declarative.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <yyjson.h>

#include "../core/config.h"
#include "../ui/list.h"
#include "books.h"
#include "scene_expression.h"
#include "scene_flow.h"

namespace rondo::shell {
namespace {

std::string str(yyjson_val* o, const char* key, const std::string& fallback = "") {
  yyjson_val* v = yyjson_obj_get(o, key);
  return yyjson_is_str(v) ? std::string(yyjson_get_str(v), yyjson_get_len(v)) : fallback;
}
float num(yyjson_val* o, const char* key, float fallback = 0) {
  yyjson_val* v = yyjson_obj_get(o, key);
  return yyjson_is_num(v) ? float(yyjson_get_num(v)) : fallback;
}
bool boolean(yyjson_val* o, const char* key, bool fallback = false) {
  yyjson_val* v = yyjson_obj_get(o, key);
  return yyjson_is_bool(v) ? yyjson_get_bool(v) : fallback;
}
std::string upperExt(const std::string& path) {
  size_t dot = path.rfind('.');
  std::string x = dot == std::string::npos ? path : path.substr(dot + 1);
  for (char& c : x) c = char(toupper((unsigned char)c));
  return x;
}

}  // namespace

struct DeclarativeScene::Impl {
  yyjson_doc* doc = nullptr;
  std::string id, activeSource, observed, packageObserved, packageScenePath;
  int64_t lastPoll = 0;
  std::unordered_map<std::string, std::string> palette;
  std::unordered_map<std::string, float> vars;
  std::unordered_map<std::string, Rect> layouts;  // logical units, in the parent's coordinates
  Rect parent;
  SceneContext* context = nullptr;
  PlaybackSceneContext* playback = nullptr;
  std::unordered_map<yyjson_val*, Rect> flowLayouts;
  std::unordered_set<std::string> reported;
  struct ActionTarget { yyjson_val* node; std::string name; };
  struct ListState { rondo::ui::WheelList wheel; };
  std::vector<ActionTarget> actions;
  std::unordered_map<yyjson_val*, ListState> lists;
  struct VisibilityMotion { bool initialized = false, target = false; int64_t started = 0; };
  std::unordered_map<yyjson_val*, VisibilityMotion> visibilityMotions;
  std::unordered_map<yyjson_val*, int64_t> animations;
  bool inputEnabled = true;
  int focus = 0;

  ~Impl() { if (doc) yyjson_doc_free(doc); }
};

namespace {

std::string nodeName(yyjson_val* node) {
  if (!node) return "scene";
  std::string id = str(node, "id");
  return id.empty() ? str(node, "type", "unknown") : id;
}
void sceneError(const std::string& path, yyjson_val* node, const std::string& reason) {
  fprintf(stderr, "rondo: scene %s: %s: %s\n", path.c_str(), nodeName(node).c_str(), reason.c_str());
}
void sceneErrorOnce(DeclarativeScene::Impl& s, yyjson_val* node, const std::string& expression, const std::string& reason) {
  std::string key = s.activeSource + "|" + nodeName(node) + "|" + expression + "|" + reason;
  if (s.reported.insert(key).second) sceneError(s.activeSource, node, reason + ": " + expression);
}

float variable(DeclarativeScene::Impl& s, const std::string& n, const Rect& screen) {
  if (n == "screen.w") return screen.w;
  if (n == "screen.h") return screen.h;
  if (n == "parent.x") return s.parent.x;
  if (n == "parent.y") return s.parent.y;
  if (n == "parent.w") return s.parent.w;
  if (n == "parent.h") return s.parent.h;
  auto v = s.vars.find(n);
  if (v != s.vars.end()) return v->second;
  size_t dot = n.rfind('.');
  if (dot != std::string::npos) {
    auto it = s.layouts.find(n.substr(0, dot));
    if (it != s.layouts.end()) {
      const Rect& r = it->second;
      std::string part = n.substr(dot + 1);
      if (part == "x") return r.x;
      if (part == "y") return r.y;
      if (part == "w") return r.w;
      if (part == "h") return r.h;
      if (part == "right") return r.right();
      if (part == "bottom") return r.bottom();
    }
  }
  if (s.context->bindings) return s.context->bindings->number(n);
  return 0;  // a hidden component has no layout; if() can still use its zero-sized references
}

float expression(DeclarativeScene::Impl& s, yyjson_val* v, float fallback = 0, yyjson_val* owner = nullptr) {
  if (yyjson_is_num(v)) return float(yyjson_get_num(v));
  if (!yyjson_is_str(v)) return fallback;
  bool ok = false;
  // screen is always the full logical canvas, not the current group's parent.
  float scale = s.context->e.p.scale;
  Rect screen{0, 0, s.context->width / scale, s.context->height / scale};
  std::string text(yyjson_get_str(v), yyjson_get_len(v));
  rondo::scene::Expression ex(text, [&](const std::string& n) { return variable(s, n, screen); });
  float out = ex.eval(&ok);
  if (!ok) sceneErrorOnce(s, owner, text, "invalid expression");
  return ok ? out : fallback;
}

bool dataBool(DeclarativeScene::Impl& s, const std::string& name) {
  return s.context->bindings && s.context->bindings->flag(name);
}

bool visible(DeclarativeScene::Impl& s, yyjson_val* v) {
  if (!v) return true;
  if (yyjson_is_bool(v)) return yyjson_get_bool(v);
  if (yyjson_is_num(v)) return yyjson_get_num(v) != 0;
  if (yyjson_is_str(v)) return dataBool(s, yyjson_get_str(v));
  if (!yyjson_is_obj(v)) return true;
  if (yyjson_val* b = yyjson_obj_get(v, "bind")) return yyjson_is_str(b) && dataBool(s, yyjson_get_str(b));
  if (yyjson_val* n = yyjson_obj_get(v, "not")) return !visible(s, n);
  if (yyjson_val* all = yyjson_obj_get(v, "all")) {
    size_t i, n;
    yyjson_val* item;
    yyjson_arr_foreach(all, i, n, item) if (!visible(s, item)) return false;
    return true;
  }
  if (yyjson_val* any = yyjson_obj_get(v, "any")) {
    size_t i, n;
    yyjson_val* item;
    yyjson_arr_foreach(any, i, n, item) if (visible(s, item)) return true;
    return false;
  }
  return true;
}

Color parseHex(const std::string& text, Color fallback) {
  if (text.empty() || (text.size() != 7 && text.size() != 9) || text[0] != '#') return fallback;
  char* end = nullptr;
  unsigned long v = strtoul(text.c_str() + 1, &end, 16);
  if (!end || *end) return fallback;
  return text.size() == 7 ? rgb(uint32_t(v)) : uint32_t(v);
}

Color colorBinding(DeclarativeScene::Impl& s, const std::string& name, Color fallback) {
  auto it = s.palette.find(name);
  if (it != s.palette.end()) return parseHex(it->second, fallback);
  return parseHex(name, fallback);
}

Color colorOf(DeclarativeScene::Impl& s, yyjson_val* v, Color fallback = 0xffffffff) {
  if (yyjson_is_str(v)) return colorBinding(s, yyjson_get_str(v), fallback);
  if (!yyjson_is_obj(v)) return fallback;
  Color c = fallback;
  if (yyjson_val* base = yyjson_obj_get(v, "color")) c = colorOf(s, base, fallback);
  float artMix = num(v, "artworkMix", 0);
  if (artMix > 0 && s.playback && !s.playback->path.empty()) {
    Color art = c;
    if (artColor(s.context->e, artOf(s.playback->path, 300), s.context->e.dp(98), &art))
      c = mix(c, art, std::min(1.f, artMix));
  }
  yyjson_val* a = yyjson_obj_get(v, "alpha");
  if (yyjson_is_num(a)) c = withAlpha(c, float(yyjson_get_num(a)));
  return c;
}

Rect layout(DeclarativeScene::Impl& s, yyjson_val* node) {
  yyjson_val* f = yyjson_obj_get(node, "frame");
  Rect r;
  if (!yyjson_is_obj(f)) return r;
  auto save = [&] {
    std::string id = str(node, "id");
    if (!id.empty()) s.layouts[id] = r;
  };
  r.w = std::max(0.f, expression(s, yyjson_obj_get(f, "w"), 0, node));
  save();
  r.h = std::max(0.f, expression(s, yyjson_obj_get(f, "h"), 0, node));
  save();  // self references: x may use this component's w, bottom may use its h
  if (yyjson_obj_get(f, "x")) r.x = expression(s, yyjson_obj_get(f, "x"), 0, node);
  else if (yyjson_obj_get(f, "right")) r.x = expression(s, yyjson_obj_get(f, "right"), 0, node) - r.w;
  if (yyjson_obj_get(f, "y")) r.y = expression(s, yyjson_obj_get(f, "y"), 0, node);
  else if (yyjson_obj_get(f, "bottom")) r.y = expression(s, yyjson_obj_get(f, "bottom"), 0, node) - r.h;
  save();
  return r;
}
void remember(DeclarativeScene::Impl& s, yyjson_val* node, Rect r) {
  std::string id = str(node, "id");
  if (!id.empty()) s.layouts[id] = r;
  if (s.flowLayouts.find(node) != s.flowLayouts.end()) s.flowLayouts[node] = r;
}
Rect pixels(Env& e, Rect r) { return {e.dpf(r.x), e.dpf(r.y), e.dpf(r.w), e.dpf(r.h)}; }

SongInfo sceneSong(const PlaybackSceneContext& c) {
  const std::string& path = c.previous ? c.fromPath : c.path;
  SongInfo song = path.empty() ? SongInfo{tr("nowPlaying.nothingPlaying"), ""} : songInfo(path);
  if (c.book && !path.empty() && std::find(c.book->paths.begin(), c.book->paths.end(), path) != c.book->paths.end())
    song = {c.book->title, c.book->author};
  return song;
}

std::string textValue(DeclarativeScene::Impl& s, const std::string& bind, yyjson_val* node) {
  if (bind.empty()) return str(node, "text");
  return s.context->bindings ? s.context->bindings->text(bind) : "";
}

void drawText(DeclarativeScene::Impl& s, yyjson_val* node, Rect r) {
  Env& e = s.context->e;
  float scale = e.p.scale;
  std::string value = textValue(s, str(node, "bind"), node);
  float fontSize = num(node, "fontSize", 12);
  bool bold = boolean(node, "bold", false);
  int maxLines = std::max(1, int(num(node, "maxLines", 1)));
  float padX = num(node, "paddingX", 0), padY = num(node, "paddingY", 0);
  std::vector<Label> lines;
  float available = std::max(0.f, e.dpf(r.w - 2 * padX));
  if (maxLines > 1) lines = wrap(e, value, fontSize, bold, available, maxLines);
  else lines.push_back(label(e, value, fontSize, bold, available));
  float contentW = 0, contentH = 0;
  for (const Label& l : lines) contentW = std::max(contentW, float(l.w)), contentH += l.h;
  yyjson_val* f = yyjson_obj_get(node, "frame");
  std::string align = str(node, "align", "left"), valign = str(node, "valign", "top");
  if (boolean(node, "autoWidth", false) && r.w > 0) {
    float oldX = r.x, oldW = r.w;
    r.w = std::min(oldW, contentW / scale + 2 * padX);
    if (align == "center") r.x = oldX + (oldW - r.w) / 2;
    else if (align == "right") r.x = oldX + oldW - r.w;
  }
  bool autoHeight = !yyjson_obj_get(f, "h");
  if (autoHeight) r.h = contentH / scale + 2 * padY;
  if (yyjson_obj_get(f, "bottom")) r.y = expression(s, yyjson_obj_get(f, "bottom"), r.bottom(), node) - r.h;
  remember(s, node, r);
  Rect pr = pixels(e, r);
  Color ink = colorOf(s, yyjson_obj_get(node, "color"));
  if (yyjson_val* bg = yyjson_obj_get(node, "background"))
    e.c.shape(pr, e.dpf(num(node, "radius", 0)), colorOf(s, bg, 0));
  float textY = pr.y + e.dpf(padY);
  if (!autoHeight) {
    float inner = pr.h - 2 * e.dpf(padY);
    if (valign == "center") textY += (inner - contentH) / 2;
    else if (valign == "bottom") textY += inner - contentH;
  }
  for (const Label& l : lines) {
    float x = pr.x + e.dpf(padX);
    float inner = pr.w - 2 * e.dpf(padX);
    if (align == "center") x += (inner - l.w) / 2;
    else if (align == "right") x += inner - l.w;
    drawLabel(e, l, x, textY, ink);
    textY += l.h;
  }
}

Icon iconNamed(const std::string& name) {
  struct Named { const char* name; Icon icon; };
  static const Named icons[] = {
      {"Chevron", Icon::Chevron}, {"Play", Icon::Play}, {"Pause", Icon::Pause}, {"Battery", Icon::Battery},
      {"Wifi", Icon::Wifi}, {"Search", Icon::Search}, {"Note", Icon::Note}, {"Shuffle", Icon::Shuffle},
      {"Repeat", Icon::Repeat}, {"Volume", Icon::Volume}, {"Check", Icon::Check}, {"Bluetooth", Icon::Bluetooth},
      {"Gear", Icon::Gear}, {"Folder", Icon::Folder}, {"Bars", Icon::Bars}, {"Info", Icon::Info},
      {"Person", Icon::Person}, {"Disc", Icon::Disc}, {"Sun", Icon::Sun}, {"Timer", Icon::Timer},
      {"Screen", Icon::Screen}, {"Cloud", Icon::Cloud}, {"Radio", Icon::Radio}, {"Power", Icon::Power},
      {"Theme", Icon::Theme}, {"Playlist", Icon::Playlist}, {"Plus", Icon::Plus}, {"Trash", Icon::Trash},
      {"Refresh", Icon::Refresh}, {"Shorts", Icon::Shorts}, {"Clock", Icon::Clock}, {"Star", Icon::Star},
      {"Photo", Icon::Photo}, {"File", Icon::File}, {"Headphones", Icon::Headphones}, {"Film", Icon::Film},
      {"People", Icon::People}, {"Tag", Icon::Tag}, {"Flame", Icon::Flame}, {"History", Icon::History},
      {"Sparkle", Icon::Sparkle}, {"Stack", Icon::Stack}, {"Tree", Icon::Tree}, {"Sliders", Icon::Sliders},
      {"Gauge", Icon::Gauge}, {"Vibrate", Icon::Vibrate}, {"Wheel", Icon::Wheel}, {"Chip", Icon::Chip},
      {"Key", Icon::Key}, {"Diamond", Icon::Diamond}, {"Queue", Icon::Queue}, {"Seek", Icon::Seek},
      {"Download", Icon::Download}, {"Sync", Icon::Sync}, {"Usb", Icon::Usb}, {"Device", Icon::Device},
      {"Broadcast", Icon::Broadcast}, {"Library", Icon::Library}, {"Mic", Icon::Mic}, {"Type", Icon::Type},
      {"Menu", Icon::Menu}, {"Wand", Icon::Wand}, {"Bolt", Icon::Bolt}, {"Lock", Icon::Lock},
      {"Captions", Icon::Captions}, {"Globe", Icon::Globe}, {"Book", Icon::Book}, {"Bookmark", Icon::Bookmark},
      {"Moon", Icon::Moon}, {"Podcast", Icon::Podcast}, {"Chat", Icon::Chat}, {"Send", Icon::Send},
      {"Ticks", Icon::Ticks}, {"Tick", Icon::Tick}, {"Smile", Icon::Smile},
  };
  for (const Named& named : icons) if (name == named.name) return named.icon;
  return Icon::Note;
}

void drawChildren(DeclarativeScene::Impl& s, yyjson_val* children, Rect parent, yyjson_val* flow = nullptr);

std::string resourcePath(DeclarativeScene::Impl& s, yyjson_val* node) {
  std::string bind = str(node, "bind");
  std::string path = bind.empty() ? str(node, "path") : s.context->bindings ? s.context->bindings->text(bind) : "";
  if (path.empty() || path[0] == '/') return path;
  size_t slash = s.activeSource.rfind('/');
  return (slash == std::string::npos ? "" : s.activeSource.substr(0, slash + 1)) + path;
}

Rect hitArea(DeclarativeScene::Impl& s, yyjson_val* node, Rect fallback) {
  yyjson_val* area = yyjson_obj_get(node, "hitArea");
  if (!yyjson_is_obj(area)) return fallback;
  Rect r = fallback;
  if (yyjson_obj_get(area, "x")) r.x = expression(s, yyjson_obj_get(area, "x"), r.x, node);
  if (yyjson_obj_get(area, "y")) r.y = expression(s, yyjson_obj_get(area, "y"), r.y, node);
  if (yyjson_obj_get(area, "w")) r.w = std::max(0.f, expression(s, yyjson_obj_get(area, "w"), r.w, node));
  if (yyjson_obj_get(area, "h")) r.h = std::max(0.f, expression(s, yyjson_obj_get(area, "h"), r.h, node));
  return r;
}

void applyFlow(DeclarativeScene::Impl& s, yyjson_val* spec, yyjson_val* children, Rect parent) {
  rondo::scene::applyFlow(spec, children, parent,
                          [&](yyjson_val* node) { return layout(s, node); },
                          [&](yyjson_val* node, const Rect& r) {
                            s.flowLayouts[node] = r;
                            remember(s, node, r);
                          },
                          [&](yyjson_val* node) { return visible(s, yyjson_obj_get(node, "visible")); },
                          [&](yyjson_val* v, float fallback, yyjson_val* owner) { return expression(s, v, fallback, owner); });
}

int listCount(DeclarativeScene::Impl& s, yyjson_val* node) {
  std::string bind = str(node, "bind");
  if (!bind.empty()) return s.context->bindings ? std::max(0, s.context->bindings->listSize(bind)) : 0;
  return int(std::min<size_t>(yyjson_arr_size(yyjson_obj_get(node, "items")), 512));
}

yyjson_val* listItem(yyjson_val* node, int index) {
  return yyjson_arr_get(yyjson_obj_get(node, "items"), size_t(index));
}

std::string listText(DeclarativeScene::Impl& s, yyjson_val* node, int index, const std::string& field) {
  std::string bind = str(node, "bind");
  if (!bind.empty()) return s.context->bindings ? s.context->bindings->listText(bind, index, field) : "";
  yyjson_val* item = listItem(node, index);
  if (field == "title") {
    std::string textBind = str(item, "bind");
    if (!textBind.empty()) return textValue(s, textBind, item);
    return str(item, "text", str(item, "title"));
  }
  return str(item, field.c_str());
}

std::string listAction(DeclarativeScene::Impl& s, yyjson_val* node, int index) {
  if (!str(node, "bind").empty()) return str(node, "action");
  std::string action = str(listItem(node, index), "action");
  return action.empty() ? str(node, "action") : action;
}

float motionEase(yyjson_val* spec, float t) {
  std::string name = str(spec, "easing", "easeOutCubic");
  t = rondo::ui::clamp01(t);
  if (name == "linear") return t;
  if (name == "easeInOutCubic") return rondo::ui::easeInOutCubic(t);
  return rondo::ui::easeOutCubic(t);
}

void drawNode(DeclarativeScene::Impl& s, yyjson_val* node, const Rect& screen) {
  (void)screen;
  Env& e = s.context->e;
  bool show = visible(s, yyjson_obj_get(node, "visible"));
  yyjson_val* transition = yyjson_obj_get(node, "transition");
  bool visibilityTransition = yyjson_is_obj(transition) && str(transition, "on") == "visible";
  int alphaPops = 0, offsetPops = 0;
  bool oldInput = s.inputEnabled;
  if (visibilityTransition) {
    auto& motion = s.visibilityMotions[node];
    if (!motion.initialized) {
      motion = {true, show, e.now - int64_t(num(transition, "duration", 200)) * kMs};
    }
    if (motion.target != show) motion.target = show, motion.started = e.now;
    int64_t duration = std::max(1, int(num(transition, "duration", 200))) * kMs;
    float t = rondo::ui::clamp01(float(e.now - motion.started) / float(duration));
    if (!show && t >= 1) return;
    float eased = motionEase(transition, t);
    float amount = show ? eased : 1 - eased;
    if (boolean(transition, "fade", true)) e.c.pushAlpha(amount), alphaPops++;
    float distance = e.dpf(num(transition, "distance", 0)) * (show ? 1 - eased : eased);
    if (distance) {
      if (str(transition, "axis", "y") == "x") e.c.pushOffset(distance, 0);
      else e.c.pushOffset(0, distance);
      offsetPops++;
    }
    if (!show) s.inputEnabled = false;
  } else if (!show) return;
  int oldLayer = e.c.currentLayer();
  if (yyjson_obj_get(node, "layer")) e.c.layer(int(num(node, "layer", oldLayer)));
  yyjson_val* opacity = yyjson_obj_get(node, "opacity");
  if (yyjson_is_num(opacity)) e.c.pushAlpha(float(yyjson_get_num(opacity))), alphaPops++;
  if (yyjson_val* animation = yyjson_obj_get(node, "animation"); yyjson_is_obj(animation)) {
    int64_t started = s.animations.emplace(node, e.now).first->second;
    float duration = std::max(1.f, num(animation, "duration", 300));
    float elapsed = std::max<int64_t>(0, e.now - started) / float(kMs);
    float t = boolean(animation, "repeat", false) ? fmodf(elapsed, duration) / duration : rondo::ui::clamp01(elapsed / duration);
    if (boolean(animation, "alternate", false)) {
      t *= 2;
      if (t > 1) t = 2 - t;
    }
    float value = num(animation, "from", 0) + (num(animation, "to", 1) - num(animation, "from", 0)) * motionEase(animation, t);
    std::string property = str(animation, "property", "opacity");
    if (property == "opacity") e.c.pushAlpha(std::clamp(value, 0.f, 1.f)), alphaPops++;
    else if (property == "x") e.c.pushOffset(e.dpf(value), 0), offsetPops++;
    else if (property == "y") e.c.pushOffset(0, e.dpf(value)), offsetPops++;
  }
  std::string type = str(node, "type");
  auto positioned = s.flowLayouts.find(node);
  Rect logical = positioned != s.flowLayouts.end() ? positioned->second : layout(s, node);
  Rect r = pixels(e, logical);
  if (type == "rect") {
    Color top = colorOf(s, yyjson_obj_get(node, "color"), 0);
    yyjson_val* bottom = yyjson_obj_get(node, "bottomColor");
    if (bottom) e.c.shape(r, e.dpf(num(node, "radius", 0)), top, colorOf(s, bottom, top));
    else e.c.shape(r, e.dpf(num(node, "radius", 0)), top);
  } else if (type == "gradient") {
    e.c.fillGradient(r, colorOf(s, yyjson_obj_get(node, "top"), 0), colorOf(s, yyjson_obj_get(node, "bottom"), 0));
  } else if (type == "text") {
    drawText(s, node, logical);
  } else if (type == "statusIcons") {
    float right = r.right();
    e.c.pushOffset(0, r.y);
    float left = statusIcons(e, right, r.h, colorOf(s, yyjson_obj_get(node, "color")), boolean(node, "showWifi", true));
    e.c.popOffset();
    logical.w = std::max(0.f, (right - left) / e.p.scale);
    logical.x = left / e.p.scale;
    remember(s, node, logical);
  } else if (type == "icon") {
    std::string bind = str(node, "bind"), name = str(node, "icon", "Note");
    if (s.playback && bind == "playback") name = s.playback->state->playing ? "Play" : "Pause";
    else if (s.playback && bind == "artworkPlaceholder") name = s.playback->book ? "Book" : "Note";
    else if (!bind.empty()) {
      std::string bound = textValue(s, bind, node);
      if (!bound.empty()) name = bound;
    }
    Color ink = colorOf(s, yyjson_obj_get(node, "color"));
    std::string active = str(node, "activeBind");
    if (!active.empty() && dataBool(s, active)) ink = colorOf(s, yyjson_obj_get(node, "activeColor"), ink);
    e.icons.draw(e.c, iconNamed(name), r, ink);
  } else if (type == "image") {
    std::string path = resourcePath(s, node);
    float a = 0;
    if (!path.empty())
      if (const Texture* tx = e.covers.get(path, std::max(1, int(r.w)), std::max(1, int(r.h)), 0, e.now, &a))
        e.c.image(*tx, r, {0, 0, 1, 1}, e.dpf(num(node, "radius", 0)), withAlpha(0xffffffff, a));
  } else if (type == "button") {
    int index = -1;
    if (s.inputEnabled && boolean(node, "focusable", !s.playback)) {
      index = int(s.actions.size());
      s.actions.push_back({node, str(node, "action")});
    }
    bool focused = index == s.focus;
    bool active = dataBool(s, str(node, "activeBind"));
    Color background = colorOf(s, yyjson_obj_get(node, "background"), 0x2dffffff);
    Color ink = colorOf(s, yyjson_obj_get(node, "color"));
    Color border = 0xffffffff;
    auto applyState = [&](const char* name) {
      yyjson_val* state = yyjson_obj_get(yyjson_obj_get(node, "states"), name);
      if (!yyjson_is_obj(state)) return;
      if (yyjson_obj_get(state, "background")) background = colorOf(s, yyjson_obj_get(state, "background"), background);
      if (yyjson_obj_get(state, "color")) ink = colorOf(s, yyjson_obj_get(state, "color"), ink);
      if (yyjson_obj_get(state, "borderColor")) border = colorOf(s, yyjson_obj_get(state, "borderColor"), border);
    };
    applyState("default");
    if (active) applyState("active");
    if (focused) applyState("focused");
    Rect area = hitArea(s, node, logical);
    float radius = num(node, "radius", 0);
    if (focused) e.c.shape(pixels(e, area), e.dpf(radius + 2), border);
    e.c.shape(r, e.dpf(radius), background);
    std::string value = textValue(s, str(node, "bind"), node);
    std::string iconName = str(node, "icon"), iconBind = str(node, "iconBind");
    if (s.playback && iconBind == "playback") iconName = s.playback->state->playing ? "Pause" : "Play";
    else if (!iconBind.empty() && s.context->bindings) {
      std::string bound = s.context->bindings->text(iconBind);
      if (!bound.empty()) iconName = bound;
    }
    float iconSize = iconName.empty() ? 0 : std::min(14.f, r.h - 4);
    float pad = e.dpf(num(node, "paddingX", 8));
    if (iconSize > 0 && value.empty()) {
      Rect iconRect{r.x + (r.w - iconSize) / 2, r.y + (r.h - iconSize) / 2, iconSize, iconSize};
      e.icons.draw(e.c, iconNamed(iconName), iconRect, ink);
    } else {
      if (iconSize > 0) e.icons.draw(e.c, iconNamed(iconName), {r.x + pad, r.y + (r.h - iconSize) / 2, iconSize, iconSize}, ink);
      float textX = r.x + pad + (iconSize > 0 ? iconSize + e.dpf(6) : 0);
      float available = std::max(0.f, r.w - 2 * pad - (iconSize > 0 ? iconSize + e.dpf(6) : 0));
      Label text = label(e, value, num(node, "fontSize", 12), boolean(node, "bold", false), available);
      drawLabel(e, text, textX + (available - text.w) / 2, r.y + (r.h - text.h) / 2, ink);
    }
  } else if (type == "list") {
    int count = listCount(s, node);
    auto& state = s.lists[node];
    float rowH = e.dpf(std::max(12.f, num(node, "rowHeight", 36)));
    state.wheel.configure(count, rowH, r.h);
    int actionIndex = -1;
    if (s.inputEnabled && count > 0) {
      actionIndex = int(s.actions.size());
      s.actions.push_back({node, str(node, "action")});
    }
    bool focused = actionIndex == s.focus;
    float pad = e.dpf(num(node, "paddingX", 10));
    e.c.pushClip(r);
    for (int i = state.wheel.first(); i <= state.wheel.last(); i++) {
      Rect row{r.x, r.y + i * rowH - state.wheel.scroll(), r.w, rowH};
      bool selected = i == state.wheel.selected();
      Color ink = colorOf(s, yyjson_obj_get(node, "color"));
      if (selected && focused) {
        e.c.shape(row, e.dpf(num(node, "radius", 5)), colorOf(s, yyjson_obj_get(node, "focusBackground")));
        ink = colorOf(s, yyjson_obj_get(node, "focusColor"), 0xff11151b);
      }
      std::string icon = listText(s, node, i, "icon");
      float x = row.x + pad, available = std::max(0.f, row.w - 2 * pad);
      if (!icon.empty()) {
        float size = std::min(e.dpf(16), rowH - e.dpf(8));
        e.icons.draw(e.c, iconNamed(icon), {x, row.y + (rowH - size) / 2, size, size}, ink);
        x += size + e.dpf(9), available -= size + e.dpf(9);
      }
      Label title = label(e, listText(s, node, i, "title"), num(node, "fontSize", 12), selected, available);
      std::string subtitle = listText(s, node, i, "subtitle");
      Label second = subtitle.empty() ? Label{} : label(e, subtitle, num(node, "subtitleSize", 10), false, available);
      float y = row.y + (rowH - title.h - second.h) / 2;
      drawLabel(e, title, x, y, ink);
      if (second.run) drawLabel(e, second, x, y + title.h, withAlpha(ink, 0.72f));
    }
    if (count * rowH > r.h && count > 0) {
      float barH = r.h * r.h / (count * rowH);
      float barY = r.y + (r.h - barH) * state.wheel.scroll() / std::max(1.f, count * rowH - r.h);
      e.c.shape({r.right() - e.dpf(3), barY, e.dpf(2), barH}, e.dpf(1), colorOf(s, yyjson_obj_get(node, "color")));
    }
    e.c.popClip();
  } else if (type == "artwork" && s.playback) {
    const PlaybackSceneContext& c = *s.playback;
    float radius = e.dpf(num(node, "radius", 0));
    float t = c.changeT;
    float ease = t < 1 ? 1.f - (1.f - t) * (1.f - t) * (1.f - t) : 1.f;
    int size = std::max(1, int(r.w));
    e.c.pushClip(r);
    if (t < 1 && !c.fromPath.empty()) {
      float a = 0;
      if (const Texture* tx = e.covers.get(artOf(c.fromPath, 400), size, size, 0, e.now, &a, 3 * 1000 * kMs))
        e.c.image(*tx, {r.x - c.changeDir * ease * r.w, r.y, r.w, r.h}, {0, 0, 1, 1}, radius,
                  withAlpha(0xffffffff, a * (1 - ease * 0.6f)));
    }
    if (!c.path.empty()) {
      float a = 0;
      if (const Texture* tx = e.covers.get(artOf(c.path, 400), size, size, 0, e.now, &a, 3 * 1000 * kMs)) {
        float dx = t < 1 ? c.changeDir * (1 - ease) * r.w : 0;
        e.c.image(*tx, {r.x + dx, r.y, r.w, r.h}, {0, 0, 1, 1}, radius, withAlpha(0xffffffff, a));
        if (c.artMissing) *c.artMissing = false;
      } else if (c.artMissing) *c.artMissing = isStream(c.path);
    } else if (c.artMissing) *c.artMissing = false;
    e.c.popClip();
  } else if (type == "progress") {
    float fraction = 0, marker = -1;
    if (s.playback) {
      const PlaybackSceneContext& c = *s.playback;
      const PlayerState& st = *c.state;
      int64_t lo = c.book ? c.chapterLo : 0;
      int64_t len = c.book ? c.chapterHi - c.chapterLo : st.durationMs;
      fraction = len > 0 ? float(st.positionMs - lo) / float(len) : 0;
      marker = c.scrubMarker;
    } else {
      float value = expression(s, yyjson_obj_get(node, "value"), 0, node);
      float maximum = expression(s, yyjson_obj_get(node, "max"), 1, node);
      fraction = maximum > 0 ? std::clamp(value / maximum, 0.f, 1.f) : 0;
    }
    progressBar(e, r, colorOf(s, yyjson_obj_get(node, "trackColor"), 0x2dffffff),
                colorOf(s, yyjson_obj_get(node, "playedColor")), fraction, int(num(node, "thumb", 0)),
                int(num(node, "bar", 2)), marker);
  } else if (type == "group") {
    e.c.pushOffset(r.x, r.y);
    if (boolean(node, "clip", false)) e.c.pushClip({0, 0, r.w, r.h});
    float padding = std::max(0.f, expression(s, yyjson_obj_get(node, "padding"), 0, node));
    e.c.pushOffset(e.dpf(padding), e.dpf(padding));
    Rect childParent{0, 0, std::max(0.f, logical.w - 2 * padding), std::max(0.f, logical.h - 2 * padding)};
    std::string transition = str(node, "transition");
    PlaybackSceneContext* c = s.playback;
    if (c && transition == "track" && c->changeT < 1) {
      float t = c->changeT, ease = 1.f - (1.f - t) * (1.f - t) * (1.f - t);
      float shift = e.dpf(num(node, "transitionDistance", 20));
      auto pass = [&](bool previous, float dx, float alpha) {
        bool was = c->previous;
        c->previous = previous;
        e.c.pushOffset(dx, 0), e.c.pushAlpha(alpha);
        drawChildren(s, yyjson_obj_get(node, "children"), childParent, yyjson_obj_get(node, "layout"));
        e.c.popAlpha(), e.c.popOffset();
        c->previous = was;
      };
      pass(true, -c->changeDir * ease * shift, std::max(0.f, 1 - ease / 0.4f));
      pass(false, c->changeDir * (1 - ease) * shift, std::max(0.f, (ease - 0.4f) / 0.6f));
    } else {
      if (c && transition == "chapter" && c->chapterT < 1) {
        float t = c->chapterT, ease = 1.f - (1.f - t) * (1.f - t);
        e.c.pushOffset(c->chapterDir * (1 - ease) * e.dpf(num(node, "transitionDistance", 16)), 0);
        e.c.pushAlpha(std::max(0.f, (ease - 0.3f) / 0.7f));
      }
      drawChildren(s, yyjson_obj_get(node, "children"), childParent, yyjson_obj_get(node, "layout"));
      if (c && transition == "chapter" && c->chapterT < 1) e.c.popAlpha(), e.c.popOffset();
    }
    e.c.popOffset();
    if (boolean(node, "clip", false)) e.c.popClip();
    e.c.popOffset();
  }
  while (offsetPops-- > 0) e.c.popOffset();
  while (alphaPops-- > 0) e.c.popAlpha();
  e.c.layer(oldLayer);
  s.inputEnabled = oldInput;
}

void drawChildren(DeclarativeScene::Impl& s, yyjson_val* children, Rect parent, yyjson_val* flow) {
  Rect old = s.parent;
  s.parent = parent;
  applyFlow(s, flow, children, parent);
  size_t i, n;
  yyjson_val* node;
  yyjson_arr_foreach(children, i, n, node) drawNode(s, node, parent);
  s.parent = old;
}

bool validateNodes(yyjson_val* nodes, int depth, int* count, const std::string& path) {
  if (!yyjson_is_arr(nodes)) {
    sceneError(path, nodes, "components must be an array");
    return false;
  }
  if (depth > 16) {
    sceneError(path, nodes, "group nesting exceeds 16 levels");
    return false;
  }
  size_t i, n;
  yyjson_val* node;
  yyjson_arr_foreach(nodes, i, n, node) {
    if (++*count > 256) {
      sceneError(path, node, "component count exceeds 256");
      return false;
    }
    if (!yyjson_is_obj(node)) {
      sceneError(path, node, "component is not an object");
      return false;
    }
    std::string type = str(node, "type");
    static const char* const types[] = {"rect", "gradient", "text", "statusIcons", "icon", "image", "button", "list", "artwork", "progress", "group"};
    bool known = false;
    for (const char* t : types) known |= type == t;
    if (!known) {
      sceneError(path, node, "unknown component type: " + type);
      return false;
    }
    if (yyjson_val* f = yyjson_obj_get(node, "frame")) {
      if (!yyjson_is_obj(f)) {
        sceneError(path, node, "frame must be an object");
        return false;
      }
    }
    if (yyjson_obj_get(node, "transition") && !yyjson_is_str(yyjson_obj_get(node, "transition")) &&
        !yyjson_is_obj(yyjson_obj_get(node, "transition"))) {
      sceneError(path, node, "transition must be a string or an object");
      return false;
    }
    if (yyjson_obj_get(node, "animation")) {
      yyjson_val* animation = yyjson_obj_get(node, "animation");
      std::string property = str(animation, "property", "opacity");
      if (!yyjson_is_obj(animation) || (property != "opacity" && property != "x" && property != "y")) {
        sceneError(path, node, "animation property must be opacity, x or y");
        return false;
      }
    }
    if (type == "button") {
      if (!yyjson_is_str(yyjson_obj_get(node, "action"))) {
        sceneError(path, node, "button action must be a string");
        return false;
      }
      if (yyjson_obj_get(node, "hitArea") && !yyjson_is_obj(yyjson_obj_get(node, "hitArea"))) {
        sceneError(path, node, "hitArea must be an object");
        return false;
      }
      if (yyjson_obj_get(node, "states") && !yyjson_is_obj(yyjson_obj_get(node, "states"))) {
        sceneError(path, node, "states must be an object");
        return false;
      }
    }
    if (type == "list") {
      yyjson_val* items = yyjson_obj_get(node, "items");
      if (items && !yyjson_is_arr(items)) {
        sceneError(path, node, "list items must be an array");
        return false;
      }
      if (!items && !yyjson_is_str(yyjson_obj_get(node, "bind"))) {
        sceneError(path, node, "list requires items or a string bind");
        return false;
      }
      size_t j, m;
      yyjson_val* item;
      yyjson_arr_foreach(items, j, m, item) {
        if (!yyjson_is_obj(item)) {
          sceneError(path, node, "list item is not an object");
          return false;
        }
        if (yyjson_obj_get(item, "action") && !yyjson_is_str(yyjson_obj_get(item, "action"))) {
          sceneError(path, item, "list item action must be a string");
          return false;
        }
      }
    }
    if (type == "group" && !validateNodes(yyjson_obj_get(node, "children"), depth + 1, count, path)) return false;
  }
  return true;
}

yyjson_doc* readScene(const std::string& path) {
  yyjson_read_err error{};
  yyjson_doc* doc = yyjson_read_file(path.c_str(), 0, nullptr, &error);
  if (!doc) {
    sceneError(path, nullptr, std::string("JSON: ") + (error.msg ? error.msg : "read failed") + " (code " + std::to_string(error.code) + ")");
    return nullptr;
  }
  yyjson_val* root = yyjson_doc_get_root(doc);
  if (!yyjson_is_obj(root)) {
    sceneError(path, root, "root must be an object");
    yyjson_doc_free(doc);
    return nullptr;
  }
  yyjson_val* version = yyjson_obj_get(root, "version");
  if (!yyjson_is_num(version)) {
    sceneError(path, root, "version is missing or is not a number");
    yyjson_doc_free(doc);
    return nullptr;
  }
  if (yyjson_get_num(version) != 1) {
    sceneError(path, root, "unsupported scene version: " + std::to_string(yyjson_get_num(version)));
    yyjson_doc_free(doc);
    return nullptr;
  }
  if (yyjson_obj_get(root, "menu") && !yyjson_is_str(yyjson_obj_get(root, "menu"))) {
    sceneError(path, root, "menu must be a component id string");
    yyjson_doc_free(doc);
    return nullptr;
  }
  int count = 0;
  if (!validateNodes(yyjson_obj_get(root, "components"), 0, &count, path) || count == 0) {
    if (count == 0) sceneError(path, root, "scene has no components");
    yyjson_doc_free(doc);
    return nullptr;
  }
  return doc;
}

struct Stamp {
  bool exists = false;
  int64_t sec = 0, nsec = 0, size = 0;
};
Stamp stampOf(const std::string& path) {
  struct stat st {};
  Stamp out;
  if (stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
    out.exists = true, out.sec = st.st_mtime, out.nsec = st.st_mtim.tv_nsec, out.size = st.st_size;
  }
  return out;
}
std::string stampKey(const std::string& path, const Stamp& s) {
  return path + "|" + std::to_string(s.sec) + "|" + std::to_string(s.nsec) + "|" + std::to_string(s.size);
}

bool safePackagePath(const std::string& path) {
  return !path.empty() && path[0] != '/' && path.find("..") == std::string::npos && path.find('\\') == std::string::npos &&
         path.find(':') == std::string::npos;
}

std::string packageDir(const std::string& id) {
  if (!safePackagePath(id)) return "";
  for (const char* root : {"/storage/sdcard0", "/storage/sdcard1"}) {
    std::string dir = std::string(root) + "/Rondo/themes/" + id;
    if (stampOf(dir + "/theme.json").exists) return dir;
  }
  return "";
}

std::string packageScene(const std::string& dir, const std::string& sceneId, std::string* name = nullptr) {
  yyjson_doc* doc = yyjson_read_file((dir + "/theme.json").c_str(), 0, nullptr, nullptr);
  yyjson_val* root = doc ? yyjson_doc_get_root(doc) : nullptr;
  yyjson_val* version = yyjson_obj_get(root, "version");
  yyjson_val* scene = yyjson_obj_get(yyjson_obj_get(root, "scenes"), sceneId.c_str());
  std::string file = yyjson_is_str(scene) ? yyjson_get_str(scene) : "";
  if (name && yyjson_is_str(yyjson_obj_get(root, "name"))) *name = yyjson_get_str(yyjson_obj_get(root, "name"));
  bool valid = yyjson_is_obj(root) && yyjson_is_num(version) && yyjson_get_num(version) == 1 && safePackagePath(file);
  if (valid) valid = stampOf(dir + "/" + file).exists;
  yyjson_doc_free(doc);
  return valid ? dir + "/" + file : "";
}

}  // namespace

bool PlaybackSceneBindings::flag(const std::string& name) const {
  const PlaybackSceneContext& c = context_;
  if (!c.state) return false;
  const PlayerState& st = *c.state;
  if (name == "isBook" || name == "book") return c.book != nullptr;
  if (name == "isMusic" || name == "music") return c.book == nullptr;
  if (name == "hasChapters") return c.book && !c.book->skips && c.chapter >= 0;
  if (name == "hasQueuePosition") return (c.book && !c.book->skips && c.chapter >= 0) || (!c.book && st.count > 1);
  if (name == "hasSource") return !c.path.empty();
  if (name == "speedChanged") return c.book && c.speed != 100;
  if (name == "sleepOn") return !sleepMark().empty();
  if (name == "playing") return st.playing;
  if (name == "paused") return !st.playing;
  if (name == "buffering") return st.buffering;
  if (name == "scrubbing") return c.scrubbing;
  if (name == "notScrubbing") return !c.scrubbing;
  if (name == "menuOpen") return c.menuOpen;
  if (name == "shuffle") return st.shuffle;
  if (name == "repeat") return st.repeat;
  if (name == "hasTrack") return !c.path.empty();
  return false;
}

float PlaybackSceneBindings::number(const std::string& name) const { return flag(name) ? 1.f : 0.f; }

int PlaybackSceneBindings::listSize(const std::string& name) const {
  if (name != "queue" || !context_.state) return 0;
  return std::max(0, std::min<int>(context_.state->count, int(g_player.queue().size())));
}

std::string PlaybackSceneBindings::listText(const std::string& name, int index, const std::string& field) const {
  if (name != "queue" || index < 0 || index >= listSize(name)) return "";
  SongInfo song = songInfo(g_player.queue()[size_t(index)]);
  if (field == "title" || field == "text") return song.title;
  if (field == "subtitle") return firstAndRest(song.subtitle).first;
  return "";
}

std::string PlaybackSceneBindings::text(const std::string& bind) const {
  const PlaybackSceneContext& c = context_;
  if (!c.state) return "";
  const PlayerState& st = *c.state;
  if (bind == "title" || bind == "artist" || bind == "album") {
    SongInfo song = sceneSong(c);
    auto parts = firstAndRest(song.subtitle);
    if (bind == "title") return song.title;
    if (bind == "artist") return parts.first;
    return parts.second;
  }
  if (bind == "header") return tr("nowPlaying.header");
  if (bind == "upNextHeader") return tr("nowPlaying.upNextHeader");
  if (bind == "scrubOption")
    return !c.book ? tr("nowPlaying.scrub") : c.book->skips ? tr("book.np.scrubBook") : tr("book.np.scrubChapter");
  if (bind == "upNextOption") return tr("nowPlaying.upNext");
  if (bind == "shuffleOption") return tr("nowPlaying.shuffle", {{"state", st.shuffle ? tr("common.on") : tr("common.off")}});
  if (bind == "repeatOption")
    return tr("nowPlaying.repeat", {{"mode", st.repeat == 1 ? tr("nowPlaying.repeatAll")
                                                : st.repeat == 2 ? tr("nowPlaying.repeatOne") : tr("common.off")}});
  if (bind == "sleepOption") {
    SleepMode mode = sleepMode();
    std::string state = mode == SleepMode::Off ? tr("common.off") : mode == SleepMode::Minutes ? sleepMark() : sleepEndName();
    return tr("sleep.option", {{"state", state}});
  }
  if (bind == "queuePosition") {
    if (c.book && !c.book->skips && c.chapter >= 0)
      return tr("book.np.chapterOf", {{"number", c.chapter + 1}, {"total", c.book->chapters.size()}});
    if (!c.book && st.count > 1) return tr("nowPlaying.position", {{"pos", st.index + 1}, {"total", st.count}});
    return "";
  }
  if (bind == "source") {
    if (c.path.empty()) return "";
    if (c.book)
      return tr("book.left", {{"time", listenTime(std::max<int64_t>(0, c.book->lengthMs - bookMsOf(c.book->fileMs, {st.index, c.shownPos})), c.speed)}});
    if (isStream(c.path)) return tr("nowPlaying.streaming", {{"codec", st.codec[0] ? st.codec : "AAC"}});
    return tr("nowPlaying.fromLibrary", {{"format", upperExt(c.path)}});
  }
  if (bind == "nextTitle") {
    std::string next = "\xe2\x80\x94";
    if (st.nextIndex >= 0 && st.nextIndex < int(g_player.queue().size())) {
      SongInfo n = songInfo(g_player.queue()[size_t(st.nextIndex)]);
      std::string by = firstAndRest(n.subtitle).first;
      next = n.title;
      if (!by.empty()) next = next.empty() ? by : next + " \xc2\xb7 " + by;
    }
    return next;
  }
  if (bind == "chapterName") return c.book && c.chapter >= 0 ? chapterName(*c.book, c.chapter) : "";
  if (bind == "chapterLeft") {
    if (!c.book || c.chapter < 0) return "";
    return tr("book.np.leftInChapter", {{"time", listenTime(std::max<int64_t>(0, c.chapterHi - c.shownPos), c.speed)}});
  }
  if (bind == "speed") return speedLabel(c.speed);
  if (bind == "sleep") return sleepMark();
  auto shown = [&](int64_t ms) { return c.book ? (ms - c.chapterLo) * 100 / std::max(1, c.speed) : ms; };
  if (bind == "elapsed") return formatTime(int(std::max<int64_t>(0, shown(c.shownPos)) / 1000));
  if (bind == "remaining") {
    int64_t remain = c.book ? std::max<int64_t>(0, shown(c.chapterLo + (c.chapterHi - c.chapterLo)) / 1000 - shown(c.shownPos) / 1000)
                            : std::max<int64_t>(0, st.durationMs / 1000 - c.shownPos / 1000);
    return "-" + formatTime(int(remain));
  }
  if (bind == "state") {
    if (c.scrubbing) return tr("nowPlaying.scrubHint");
    if (st.buffering) return tr("nowPlaying.loading");
    return st.playing ? tr("nowPlaying.playing") : tr("nowPlaying.paused");
  }
  return "";
}

std::vector<SceneTheme> availableSceneThemes() {
  std::vector<SceneTheme> out;
  std::unordered_set<std::string> seen;
  for (const char* root : {"/storage/sdcard0", "/storage/sdcard1"}) {
    std::string base = std::string(root) + "/Rondo/themes";
    DIR* dir = opendir(base.c_str());
    if (!dir) continue;
    while (dirent* entry = readdir(dir)) {
      std::string id = entry->d_name;
      if (id.empty() || id[0] == '.' || seen.count(id)) continue;
      std::string path = base + "/" + id, name = id;
      if (!packageScene(path, "nowPlaying", &name).empty()) {
        out.push_back({id, name});
        seen.insert(id);
      }
    }
    closedir(dir);
  }
  std::sort(out.begin(), out.end(), [](const SceneTheme& a, const SceneTheme& b) { return a.name < b.name; });
  return out;
}

DeclarativeScene::DeclarativeScene(std::string id) : impl_(std::make_unique<Impl>()) {
  impl_->id = std::move(id);
}
DeclarativeScene::~DeclarativeScene() = default;
bool DeclarativeScene::valid() const { return impl_->doc != nullptr; }
bool DeclarativeScene::hasMenu() const {
  return impl_->doc && yyjson_is_str(yyjson_obj_get(yyjson_doc_get_root(impl_->doc), "menu"));
}
bool DeclarativeScene::animating(int64_t now) const {
  const Impl& s = *impl_;
  for (const auto& [node, motion] : s.visibilityMotions) {
    int64_t duration = std::max(1, int(num(yyjson_obj_get(node, "transition"), "duration", 200))) * kMs;
    if (now < motion.started + duration) return true;
  }
  for (const auto& [node, started] : s.animations) {
    yyjson_val* animation = yyjson_obj_get(node, "animation");
    if (boolean(animation, "repeat", false)) return true;
    if (now < started + int64_t(std::max(1.f, num(animation, "duration", 300)) * kMs)) return true;
  }
  return false;
}
std::string DeclarativeScene::source() const { return impl_->activeSource; }

bool DeclarativeScene::refresh(const std::string& assetsDir, int64_t now, bool force) {
  Impl& s = *impl_;
  if (!force && now - s.lastPoll < 500 * kMs) return false;
  s.lastPoll = now;
  const std::string file = s.id + ".json";
  const std::string bundled = assetsDir + "/themes/" + file;
  std::string candidate = bundled;
  if (s.id == "now_playing" && !g_config.theme.package.empty()) {
    std::string dir = packageDir(g_config.theme.package);
    Stamp manifest = stampOf(dir + "/theme.json");
    std::string key = stampKey(dir, manifest);
    if (key != s.packageObserved) {
      s.packageObserved = key;
      s.packageScenePath = dir.empty() ? "" : packageScene(dir, "nowPlaying");
      if (s.packageScenePath.empty()) fprintf(stderr, "rondo: invalid theme package %s; using the bundled scene\n", g_config.theme.package.c_str());
    }
    if (!s.packageScenePath.empty()) candidate = s.packageScenePath;
  } else {
    for (const char* root : {"/storage/sdcard0", "/storage/sdcard1"}) {
      std::string path = std::string(root) + "/Rondo/themes/" + file;
      if (stampOf(path).exists) { candidate = path; break; }
    }
  }
  Stamp stamp = stampOf(candidate);
  std::string key = stampKey(candidate, stamp);
  if (!force && key == s.observed && s.doc) return false;
  s.observed = key;
  yyjson_doc* next = stamp.exists ? readScene(candidate) : nullptr;
  std::string source = candidate;
  if (!next && candidate != bundled) {
    fprintf(stderr, "rondo: invalid scene %s; using the bundled scene\n", candidate.c_str());
    next = readScene(bundled), source = bundled;
  }
  if (!next) {
    fprintf(stderr, "rondo: no valid %s scene at %s\n", s.id.c_str(), source.c_str());
    return false;
  }
  if (s.doc) yyjson_doc_free(s.doc);
  s.doc = next, s.activeSource = source;
  s.palette.clear(), s.vars.clear();
  s.reported.clear(), s.lists.clear();
  s.visibilityMotions.clear(), s.animations.clear();
  yyjson_val* root = yyjson_doc_get_root(s.doc);
  size_t i, n;
  yyjson_val *k, *v;
  yyjson_obj_foreach(yyjson_obj_get(root, "palette"), i, n, k, v)
      if (yyjson_is_str(v)) s.palette[yyjson_get_str(k)] = yyjson_get_str(v);
  yyjson_obj_foreach(yyjson_obj_get(root, "vars"), i, n, k, v)
      if (yyjson_is_num(v)) s.vars[yyjson_get_str(k)] = float(yyjson_get_num(v));
  return true;
}

void DeclarativeScene::draw(SceneContext& context) { draw(context, nullptr); }
void DeclarativeScene::draw(PlaybackSceneContext& context) { draw(context, &context); }
void DeclarativeScene::draw(SceneContext& context, PlaybackSceneContext* playback) {
  if (!impl_->doc || (playback && !playback->state)) return;
  Impl& s = *impl_;
  s.context = &context;
  s.playback = playback;
  if (playback) playback->previous = false;
  s.layouts.clear();
  s.flowLayouts.clear();
  s.actions.clear();
  s.inputEnabled = true;
  float scale = context.e.p.scale;
  Rect screen{0, 0, context.width / scale, context.height / scale};
  s.parent = screen;
  yyjson_val* root = yyjson_doc_get_root(s.doc);
  size_t i, n;
  yyjson_val* node;
  yyjson_arr_foreach(yyjson_obj_get(root, "components"), i, n, node) drawNode(s, node, screen);
  if (s.focus < 0 || s.focus >= int(s.actions.size())) s.focus = 0;
  context.e.c.layer(0);
  s.context = nullptr;
  s.playback = nullptr;
}

bool DeclarativeScene::handleAction(Action action, int steps, const std::function<bool(const std::string&)>& handler) {
  return handleAction(action, steps, [&](const std::string& name, int) { return handler && handler(name); });
}

bool DeclarativeScene::handleAction(Action action, int steps, const std::function<bool(const std::string&, int)>& handler) {
  Impl& s = *impl_;
  if (s.actions.empty()) return false;
  if (s.focus < 0 || s.focus >= int(s.actions.size())) s.focus = 0;
  Impl::ActionTarget& target = s.actions[size_t(s.focus)];
  bool isList = str(target.node, "type") == "list";
  if (action == Action::Up || action == Action::Down) {
    int direction = action == Action::Down ? 1 : -1;
    if (isList) {
      s.lists[target.node].wheel.move(direction * steps);
      return true;
    }
    s.focus = std::clamp(s.focus + direction * steps, 0, int(s.actions.size()) - 1);
    return true;
  }
  if (action != Action::Select || !handler) return false;
  if (isList) {
    int index = s.lists[target.node].wheel.selected();
    std::string name = listAction(s, target.node, index);
    return !name.empty() && handler(name, index);
  }
  return !target.name.empty() && handler(target.name, -1);
}

}  // namespace rondo::shell
