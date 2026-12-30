#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include <yyjson.h>

namespace rondo::scene {

inline std::string str(yyjson_val* object, const char* key, const std::string& fallback = "") {
  yyjson_val* v = yyjson_obj_get(object, key);
  return yyjson_is_str(v) ? std::string(yyjson_get_str(v), yyjson_get_len(v)) : fallback;
}

inline float aligned(const std::string& align, float freeSpace) {
  if (align == "center") return freeSpace / 2;
  if (align == "end") return freeSpace;
  return 0;
}

template <typename R, typename LayoutFn, typename RememberFn, typename VisibleFn, typename ExpressionFn>
void applyFlow(yyjson_val* spec, yyjson_val* children, R parent, LayoutFn layout, RememberFn remember,
               VisibleFn visible, ExpressionFn expression) {
  if (!yyjson_is_obj(spec)) return;
  bool row = false, column = false;
  if (yyjson_val* direction = yyjson_obj_get(spec, "direction")) {
    if (yyjson_is_str(direction)) {
      std::string value = yyjson_get_str(direction);
      row = value == "row";
      column = value == "column";
    }
  }
  if (!row && !column) return;
  float gap = std::max(0.f, expression(yyjson_obj_get(spec, "gap"), 0.f, spec));
  struct Item { yyjson_val* node; R r; };
  std::vector<Item> items;
  float used = 0, cross = 0;
  size_t i, n;
  yyjson_val* node;
  yyjson_arr_foreach(children, i, n, node) {
    if (!visible(node)) continue;
    R r = layout(node);
    if (yyjson_obj_get(node, "position") && yyjson_is_str(yyjson_obj_get(node, "position")) &&
        std::string(yyjson_get_str(yyjson_obj_get(node, "position"))) == "absolute") continue;
    items.push_back({node, r});
    used += row ? r.w : r.h;
    cross = std::max(cross, row ? r.h : r.w);
  }
  if (items.empty()) return;
  used += gap * float(items.size() - 1);
  float cursor = aligned(str(spec, "align", "start"), (row ? parent.w : parent.h) - used);
  float crossAt = aligned(str(spec, "crossAlign", "start"), (row ? parent.h : parent.w) - cross);
  for (Item& item : items) {
    if (row) {
      item.r.x = cursor, item.r.y = crossAt;
      cursor += item.r.w + gap;
    } else {
      item.r.x = crossAt, item.r.y = cursor;
      cursor += item.r.h + gap;
    }
    remember(item.node, item.r);
  }
}

}  // namespace rondo::scene
