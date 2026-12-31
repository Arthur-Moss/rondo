#include <algorithm>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include <yyjson.h>

#include "../../native/shell/scene_expression.h"
#include "../../native/shell/scene_flow.h"

namespace {

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  float right() const { return x + w; }
  float bottom() const { return y + h; }
};

struct CheckScene {
  std::string source;
  float scale = 1;
  Rect parent, screen, offset;
  int errors = 0;
  std::unordered_map<std::string, float> vars;
  std::unordered_map<std::string, Rect> layouts;
  std::unordered_map<yyjson_val*, Rect> flowLayouts;
};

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
std::string nodeName(yyjson_val* node) {
  std::string id = str(node, "id");
  return id.empty() ? str(node, "type", "unknown") : id;
}
bool visibleFlag(const std::string& name) {
  if (name == "isMusic" || name == "music" || name == "playing" || name == "hasQueuePosition" || name == "hasSource" ||
      name == "notScrubbing" || name == "hasTrack") return true;
  return false;
}
bool dataBool(CheckScene&, const std::string& name) { return visibleFlag(name); }
bool visible(CheckScene& s, yyjson_val* v) {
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

float variable(CheckScene& s, const std::string& n, const Rect& screen) {
  if (n == "screen.w") return screen.w;
  if (n == "screen.h") return screen.h;
  if (n == "parent.x") return s.parent.x;
  if (n == "parent.y") return s.parent.y;
  if (n == "parent.w") return s.parent.w;
  if (n == "parent.h") return s.parent.h;
  if (n == "textScale") return s.scale;
  if (n == "previewProgress") return 0.5f;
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
  return 0;
}

float expression(CheckScene& s, yyjson_val* v, float fallback = 0, yyjson_val* owner = nullptr) {
  if (yyjson_is_num(v)) return float(yyjson_get_num(v));
  if (!yyjson_is_str(v)) return fallback;
  std::string text(yyjson_get_str(v), yyjson_get_len(v));
  rondo::scene::Expression ex(text, [&](const std::string& n) { return variable(s, n, s.screen); });
  bool ok = false;
  float out = ex.eval(&ok);
  if (!ok) {
    fprintf(stderr, "%s: %s: invalid expression: %s\n", s.source.c_str(), nodeName(owner).c_str(), text.c_str());
    s.errors++;
  }
  return ok ? out : fallback;
}

void remember(CheckScene& s, yyjson_val* node, Rect r) {
  std::string id = str(node, "id");
  if (!id.empty()) s.layouts[id] = r;
  if (s.flowLayouts.find(node) != s.flowLayouts.end()) s.flowLayouts[node] = r;
}

Rect layout(CheckScene& s, yyjson_val* node) {
  yyjson_val* f = yyjson_obj_get(node, "frame");
  Rect r;
  if (!yyjson_is_obj(f)) return r;
  auto save = [&] { remember(s, node, r); };
  r.w = std::max(0.f, expression(s, yyjson_obj_get(f, "w"), 0, node));
  save();
  r.h = std::max(0.f, expression(s, yyjson_obj_get(f, "h"), 0, node));
  if (str(node, "type") == "text" && !yyjson_obj_get(f, "h")) {
    int lines = std::max(1, int(num(node, "maxLines", 1)));
    r.h = num(node, "fontSize", 12) * 1.2f * lines + 2 * num(node, "paddingY", 0);
  }
  save();
  if (yyjson_obj_get(f, "x")) r.x = expression(s, yyjson_obj_get(f, "x"), 0, node);
  else if (yyjson_obj_get(f, "right")) r.x = expression(s, yyjson_obj_get(f, "right"), 0, node) - r.w;
  if (yyjson_obj_get(f, "y")) r.y = expression(s, yyjson_obj_get(f, "y"), 0, node);
  else if (yyjson_obj_get(f, "bottom")) r.y = expression(s, yyjson_obj_get(f, "bottom"), 0, node) - r.h;
  save();
  return r;
}

Rect hitArea(CheckScene& s, yyjson_val* node, Rect fallback) {
  yyjson_val* area = yyjson_obj_get(node, "hitArea");
  if (!yyjson_is_obj(area)) return fallback;
  Rect r = fallback;
  if (yyjson_obj_get(area, "x")) r.x = expression(s, yyjson_obj_get(area, "x"), r.x, node);
  if (yyjson_obj_get(area, "y")) r.y = expression(s, yyjson_obj_get(area, "y"), r.y, node);
  if (yyjson_obj_get(area, "w")) r.w = std::max(0.f, expression(s, yyjson_obj_get(area, "w"), r.w, node));
  if (yyjson_obj_get(area, "h")) r.h = std::max(0.f, expression(s, yyjson_obj_get(area, "h"), r.h, node));
  return r;
}

bool intersects(const Rect& a, const Rect& b) {
  return std::max(a.x, b.x) < std::min(a.right(), b.right()) && std::max(a.y, b.y) < std::min(a.bottom(), b.bottom());
}

struct CheckArea { yyjson_val* node; Rect r; };
std::vector<CheckArea> areas;

void drawChildren(CheckScene& s, yyjson_val* children, Rect parent, yyjson_val* flow, bool clipped);

void drawNode(CheckScene& s, yyjson_val* node, const Rect& screen, bool clipped) {
  if (!visible(s, yyjson_obj_get(node, "visible"))) return;
  auto positioned = s.flowLayouts.find(node);
  Rect logical = positioned != s.flowLayouts.end() ? positioned->second : layout(s, node);
  std::string type = str(node, "type");
  Rect global{logical.x + s.offset.x + s.parent.x, logical.y + s.offset.y + s.parent.y, logical.w, logical.h};
  if ((type == "button" || type == "text" || type == "list") &&
      (global.x < 0 || global.y < 0 || global.right() > s.screen.w || global.bottom() > s.screen.h)) {
    fprintf(stderr, "%s: %s: outside screen: x=%.2f y=%.2f w=%.2f h=%.2f\n",
            s.source.c_str(), nodeName(node).c_str(), global.x, global.y, global.w, global.h);
    s.errors++;
  }
  if (type == "group") {
    float padding = std::max(0.f, expression(s, yyjson_obj_get(node, "padding"), 0, node));
    Rect content{0, 0, std::max(0.f, logical.w - 2 * padding), std::max(0.f, logical.h - 2 * padding)};
    Rect old = s.offset;
    s.offset.x = global.x + padding;
    s.offset.y = global.y + padding;
    drawChildren(s, yyjson_obj_get(node, "children"), content, yyjson_obj_get(node, "layout"),
                 clipped || boolean(node, "clip", false));
    s.offset = old;
  } else if (type == "button") {
    Rect area = hitArea(s, node, logical);
    area.x += s.offset.x + s.parent.x;
    area.y += s.offset.y + s.parent.y;
    areas.push_back({node, area});
  } else if (type == "list" || (type == "text" && !boolean(node, "autoWidth", false))) {
    areas.push_back({node, global});
  }
}

void drawChildren(CheckScene& s, yyjson_val* children, Rect parent, yyjson_val* flow, bool clipped) {
  Rect old = s.parent;
  s.parent = parent;
  rondo::scene::applyFlow(flow, children, parent,
                          [&](yyjson_val* node) { return layout(s, node); },
                          [&](yyjson_val* node, const Rect& r) {
                            s.flowLayouts[node] = r;
                            remember(s, node, r);
                          },
                          [&](yyjson_val* node) { return visible(s, yyjson_obj_get(node, "visible")); },
                          [&](yyjson_val* v, float fallback, yyjson_val* owner) { return expression(s, v, fallback, owner); });
  size_t i, n;
  yyjson_val* node;
  yyjson_arr_foreach(children, i, n, node) drawNode(s, node, s.parent, clipped);
  s.parent = old;
}

int checkScene(const std::string& path, float scale) {
  yyjson_read_err error{};
  yyjson_doc* doc = yyjson_read_file(path.c_str(), 0, nullptr, &error);
  if (!doc) {
    fprintf(stderr, "%s: JSON error: %s\n", path.c_str(), error.msg ? error.msg : "read failed");
    return 1;
  }
  CheckScene s;
  s.source = path + " (textScale " + std::to_string(scale) + ")";
  s.scale = scale;
  s.screen = Rect{0, 0, 480 / scale, 360 / scale};
  s.parent = s.screen;
  yyjson_val* root = yyjson_doc_get_root(doc);
  size_t i, n;
  yyjson_val *k, *v;
  yyjson_obj_foreach(yyjson_obj_get(root, "vars"), i, n, k, v)
    if (yyjson_is_num(v)) s.vars[yyjson_get_str(k)] = float(yyjson_get_num(v));
  areas.clear();
  drawChildren(s, yyjson_obj_get(root, "components"), s.parent, nullptr, false);
  for (size_t a = 0; a < areas.size(); a++) {
    for (size_t b = a + 1; b < areas.size(); b++) {
      if (intersects(areas[a].r, areas[b].r)) {
        fprintf(stderr, "%s: overlapping elements: %s / %s\n", s.source.c_str(), nodeName(areas[a].node).c_str(),
                nodeName(areas[b].node).c_str());
        s.errors++;
      }
    }
  }
  yyjson_doc_free(doc);
  return s.errors == 0 ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  int result = 0;
  std::vector<std::string> scenes = {
      "native/assets/themes/now_playing.json",
      "native/assets/themes/scene_preview.json",
      "native/assets/themes/layout_preview.json",
      "native/assets/themes/player_preview.json",
      "native/assets/theme-examples/aurora/now_playing.json",
      "native/assets/theme-examples/PipBoy/now_playing.json",
  };
  if (argc > 1) scenes.assign(argv + 1, argv + argc);
  for (const std::string& scene : scenes)
    for (float scale : {1.25f, 1.4f, 1.55f}) result |= checkScene(scene, scale);
  if (!result) printf("layout_check: all scenes fit, no overlapping elements\n");
  return result;
}
