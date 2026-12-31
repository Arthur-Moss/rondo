#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "scene_check.h"

namespace {

struct PreviewCanvas {
  static constexpr int W = 480, H = 360;
  std::array<uint8_t, W * H * 4> pixels{};
  Rect clip{0, 0, W, H};
  std::vector<Rect> clips;
  float scale = 1;

  PreviewCanvas() {
    for (int i = 0; i < W * H; i++) pixels[size_t(i * 4 + 3)] = 255;
  }
  Rect physical(Rect r) const { return {r.x * scale, r.y * scale, r.w * scale, r.h * scale}; }
  void blend(int x, int y, uint32_t color, float opacity = 1) {
    if (x < clip.x || y < clip.y || x >= clip.right() || y >= clip.bottom() || x < 0 || y < 0 || x >= W || y >= H) return;
    size_t at = size_t((y * W + x) * 4);
    float a = ((color >> 24) & 255) / 255.f * opacity;
    for (int c = 0; c < 3; c++) {
      uint8_t source = uint8_t(color >> (16 - c * 8));
      pixels[at + c] = uint8_t(pixels[at + c] * (1 - a) + source * a);
    }
    pixels[at + 3] = 255;
  }
  void rect(Rect r, uint32_t color, float opacity = 1) {
    Rect p = physical(r);
    int x0 = floorf(p.x), y0 = floorf(p.y), x1 = ceilf(p.right()), y1 = ceilf(p.bottom());
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) blend(x, y, color, opacity);
  }
  void gradient(Rect r, uint32_t top, uint32_t bottom, float opacity) {
    Rect p = physical(r);
    int y0 = floorf(p.y), y1 = ceilf(p.bottom());
    for (int y = y0; y < y1; y++) {
      float t = y1 > y0 ? float(y - y0) / (y1 - y0) : 0;
      uint32_t color = 0;
      for (int c = 0; c < 3; c++) {
        int a = (top >> (16 - c * 8)) & 255, b = (bottom >> (16 - c * 8)) & 255;
        color |= uint32_t(a + (b - a) * t) << (16 - c * 8);
      }
      color |= ((top >> 24) + uint32_t(((bottom >> 24) - (top >> 24)) * t)) << 24;
      for (int x = floorf(p.x); x < ceilf(p.right()); x++) blend(x, y, color, opacity);
    }
  }
};

uint32_t previewColor(CheckScene& s, yyjson_val* value, uint32_t fallback = 0xffffffff) {
  if (yyjson_is_obj(value)) {
    uint32_t base = previewColor(s, yyjson_obj_get(value, "color"), fallback);
    yyjson_val* alpha = yyjson_obj_get(value, "alpha");
    if (yyjson_is_num(alpha)) base = (base & 0xffffff) | (uint32_t(std::clamp(float(yyjson_get_num(alpha)), 0.f, 1.f) * 255) << 24);
    return base;
  }
  if (!yyjson_is_str(value)) return fallback;
  std::string text = yyjson_get_str(value);
  auto named = s.palette.find(text);
  if (named != s.palette.end()) text = named->second;
  if (text.size() != 7 && text.size() != 9 || text[0] != '#') return fallback;
  uint32_t v = uint32_t(strtoul(text.c_str() + 1, nullptr, 16));
  return text.size() == 7 ? v | 0xff000000 : v;
}

struct Glyph { char c; uint8_t col[5]; };
const Glyph* glyph(char c) {
  static const Glyph glyphs[] = {
      {' ', {0, 0, 0, 0, 0}}, {'A', {0x7e, 9, 9, 9, 0x7e}}, {'B', {0x7f, 0x49, 0x49, 0x49, 0x36}},
      {'C', {0x3e, 0x41, 0x41, 0x41, 0x22}}, {'D', {0x7f, 0x41, 0x41, 0x22, 0x1c}},
      {'E', {0x7f, 0x49, 0x49, 0x49, 0x41}}, {'F', {0x7f, 9, 9, 9, 1}},
      {'G', {0x3e, 0x41, 0x41, 0x51, 0x32}}, {'H', {0x7f, 8, 8, 8, 0x7f}},
      {'I', {0, 0x41, 0x7f, 0x41, 0}}, {'J', {0x20, 0x40, 0x41, 0x3f, 1}},
      {'K', {0x7f, 8, 0x14, 0x22, 0x41}}, {'L', {0x7f, 0x40, 0x40, 0x40, 0x40}},
      {'M', {0x7f, 2, 0x0c, 2, 0x7f}}, {'N', {0x7f, 4, 8, 0x10, 0x7f}},
      {'O', {0x3e, 0x41, 0x41, 0x41, 0x3e}}, {'P', {0x7f, 9, 9, 9, 6}},
      {'Q', {0x3e, 0x41, 0x51, 0x21, 0x5e}}, {'R', {0x7f, 9, 0x19, 0x29, 0x46}},
      {'S', {0x46, 0x49, 0x49, 0x49, 0x31}}, {'T', {1, 1, 0x7f, 1, 1}},
      {'U', {0x3f, 0x40, 0x40, 0x40, 0x3f}}, {'V', {0x1f, 0x20, 0x40, 0x20, 0x1f}},
      {'W', {0x7f, 0x20, 0x18, 0x20, 0x7f}}, {'X', {0x63, 0x14, 8, 0x14, 0x63}},
      {'Y', {3, 4, 0x78, 4, 3}}, {'Z', {0x61, 0x51, 0x49, 0x45, 0x43}},
      {'0', {0x3e, 0x51, 0x49, 0x45, 0x3e}}, {'1', {0, 0x42, 0x7f, 0x40, 0}},
      {'2', {0x42, 0x61, 0x51, 0x49, 0x46}}, {'3', {0x21, 0x41, 0x45, 0x4b, 0x31}},
      {'4', {0x18, 0x14, 0x12, 0x7f, 0x10}}, {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
      {'6', {0x3c, 0x4a, 0x49, 0x49, 0x30}}, {'7', {1, 0x71, 9, 5, 3}},
      {'8', {0x36, 0x49, 0x49, 0x49, 0x36}}, {'9', {6, 0x49, 0x49, 0x29, 0x1e}},
      {'/', {0x20, 0x10, 8, 4, 2}}, {'-', {8, 8, 8, 8, 8}}, {'.', {0, 0x60, 0x60, 0, 0}},
      {':', {0, 0x36, 0x36, 0, 0}}, {'_', {0x40, 0x40, 0x40, 0x40, 0x40}},
      {'+', {8, 8, 0x3e, 8, 8}}, {'%', {0x23, 0x13, 8, 0x64, 0x62}},
      {'(', {0, 0x1c, 0x22, 0x41, 0}}, {')', {0, 0x41, 0x22, 0x1c, 0}},
      {'?', {2, 1, 0x51, 9, 6}},
  };
  c = char(toupper((unsigned char)c));
  for (const Glyph& g : glyphs) if (g.c == c) return &g;
  return &glyphs[sizeof(glyphs) / sizeof(glyphs[0]) - 1];
}

void previewText(PreviewCanvas& c, const std::string& text, Rect r, float fontSize, uint32_t color,
                 const std::string& align = "left", const std::string& valign = "top", float opacity = 1) {
  int size = std::max(1, int(fontSize * c.scale / 8 + 0.5f));
  float width = text.size() * 6 * size / c.scale, height = 7.f * size / c.scale;
  if (align == "center") r.x += (r.w - width) / 2;
  else if (align == "right") r.x += r.w - width;
  if (valign == "center") r.y += (r.h - height) / 2;
  else if (valign == "bottom") r.y += r.h - height;
  for (size_t i = 0; i < text.size(); i++) {
    const Glyph* g = glyph(text[i]);
    for (int col = 0; col < 5; col++)
      for (int row = 0; row < 7; row++)
        if (g->col[col] & (1 << row)) c.rect({r.x + i * 6 * size / c.scale + col * size / c.scale,
                                              r.y + row * size / c.scale, size / c.scale, size / c.scale}, color, opacity);
  }
}

std::string previewValue(yyjson_val* node) {
  std::string bind = str(node, "bind");
  if (bind.empty()) return str(node, "text");
  if (bind == "title") return "TRACK TITLE";
  if (bind == "artist") return "ARTIST NAME";
  if (bind == "album") return "ALBUM NAME";
  if (bind == "source") return "LIBRARY / FLAC";
  if (bind == "header") return "NOW PLAYING";
  if (bind == "upNextHeader") return "UP NEXT";
  if (bind == "nextTitle") return "NEXT TRACK";
  if (bind == "queuePosition") return "1 / 12";
  if (bind == "elapsed") return "02:14";
  if (bind == "remaining") return "-03:45";
  if (bind == "state") return "PLAYING";
  if (bind == "chapterName") return "CHAPTER NAME";
  if (bind == "chapterLeft") return "12 MIN LEFT";
  if (bind == "speed") return "1.0X";
  if (bind == "sleep") return "30 MIN";
  if (bind == "scrubOption") return "SCRUB";
  if (bind == "upNextOption") return "UP NEXT";
  if (bind == "shuffleOption") return "SHUFFLE: OFF";
  if (bind == "repeatOption") return "REPEAT: OFF";
  if (bind == "sleepOption") return "SLEEP: OFF";
  if (bind == "button") return "TOGGLE";
  if (bind == "hint") return "PREVIEW";
  if (bind == "version") return "RONDO V1";
  return bind;
}

std::string previewIcon(CheckScene& s, yyjson_val* node) {
  std::string name = str(node, "icon");
  std::string bind = str(node, "bind"), iconBind = str(node, "iconBind");
  if (bind == "artworkPlaceholder") return "N";
  if (bind == "playback" || iconBind == "playback") return "P";
  if (!iconBind.empty()) name = iconBind;
  if (name.empty()) name = "Note";
  return name.substr(0, 1);
}

int previewListCount(yyjson_val* node) {
  return str(node, "bind") == "queue" ? 3 : int(yyjson_arr_size(yyjson_obj_get(node, "items")));
}

std::string previewListText(CheckScene& s, yyjson_val* node, int index) {
  if (str(node, "bind") == "queue") return index == 0 ? "CURRENT TRACK" : "QUEUED TRACK";
  yyjson_val* item = yyjson_arr_get(yyjson_obj_get(node, "items"), size_t(index));
  std::string bind = str(item, "bind");
  return bind.empty() ? str(item, "text", str(item, "title")) : previewValue(item);
}

void renderNode(CheckScene& s, yyjson_val* node, Rect r) {
  PreviewCanvas& c = *static_cast<PreviewCanvas*>(s.renderer);
  float opacity = std::clamp(num(node, "opacity", 1), 0.f, 1.f);
  std::string type = str(node, "type");
  if (type == "rect") {
    c.rect(r, previewColor(s, yyjson_obj_get(node, "color"), 0), opacity);
  } else if (type == "gradient") {
    c.gradient(r, previewColor(s, yyjson_obj_get(node, "top"), 0), previewColor(s, yyjson_obj_get(node, "bottom"), 0), opacity);
  } else if (type == "text") {
    previewText(c, previewValue(node), r, num(node, "fontSize", 12), previewColor(s, yyjson_obj_get(node, "color")),
                str(node, "align", "left"), str(node, "valign", "top"), opacity);
  } else if (type == "statusIcons") {
    previewText(c, "WIFI BAT", r, 8, previewColor(s, yyjson_obj_get(node, "color")), "right", "center", opacity);
  } else if (type == "icon") {
    c.rect(r, previewColor(s, yyjson_obj_get(node, "color")), opacity * 0.25f);
    previewText(c, previewIcon(s, node), r, std::min(12.f, r.h), previewColor(s, yyjson_obj_get(node, "color")), "center", "center", opacity);
  } else if (type == "image") {
    c.rect(r, 0x55000000, opacity);
    previewText(c, "IMG", r, 9, 0xffffffff, "center", "center", opacity);
  } else if (type == "artwork") {
    c.gradient(r, 0xff304050, 0xff101820, opacity);
    previewText(c, "N", r, 20, 0xffffffff, "center", "center", opacity);
  } else if (type == "progress") {
    c.rect(r, previewColor(s, yyjson_obj_get(node, "trackColor"), 0x2dffffff), opacity);
    Rect played = r;
    played.w *= 0.62f;
    c.rect(played, previewColor(s, yyjson_obj_get(node, "playedColor")), opacity);
  } else if (type == "button") {
    uint32_t background = previewColor(s, yyjson_obj_get(node, "background"), 0x2dffffff);
    uint32_t ink = previewColor(s, yyjson_obj_get(node, "color"));
    yyjson_val* state = yyjson_obj_get(yyjson_obj_get(node, "states"), "default");
    if (yyjson_obj_get(state, "background")) background = previewColor(s, yyjson_obj_get(state, "background"), background);
    if (yyjson_obj_get(state, "color")) ink = previewColor(s, yyjson_obj_get(state, "color"), ink);
    if (dataBool(s, str(node, "activeBind"))) {
      state = yyjson_obj_get(yyjson_obj_get(node, "states"), "active");
      if (yyjson_obj_get(state, "background")) background = previewColor(s, yyjson_obj_get(state, "background"), background);
      if (yyjson_obj_get(state, "color")) ink = previewColor(s, yyjson_obj_get(state, "color"), ink);
    }
    c.rect(r, background, opacity);
    std::string text = previewValue(node);
    if (text.empty()) text = previewIcon(s, node);
    previewText(c, text, r, num(node, "fontSize", 12), ink, "center", "center", opacity);
  } else if (type == "list") {
    int count = std::min(previewListCount(node), std::max(0, int(r.h / std::max(12.f, num(node, "rowHeight", 36)))));
    float rowH = num(node, "rowHeight", 36);
    for (int i = 0; i < count; i++) {
      Rect row{r.x, r.y + i * rowH, r.w, rowH};
      if (i == 0) c.rect(row, previewColor(s, yyjson_obj_get(node, "focusBackground")), opacity);
      std::string text = previewListText(s, node, i);
      previewText(c, text, {row.x + 6, row.y, row.w - 12, row.h}, num(node, "fontSize", 12),
                  i == 0 ? previewColor(s, yyjson_obj_get(node, "focusColor"), 0xff11151b)
                         : previewColor(s, yyjson_obj_get(node, "color")), "left", "center", opacity);
    }
  }
}

void pushClip(CheckScene& s, Rect r) {
  PreviewCanvas& c = *static_cast<PreviewCanvas*>(s.renderer);
  c.clips.push_back(c.clip);
  Rect p = c.physical(r);
  c.clip.x = std::max(c.clip.x, p.x), c.clip.y = std::max(c.clip.y, p.y);
  float right = std::min(c.clip.right(), p.right()), bottom = std::min(c.clip.bottom(), p.bottom());
  c.clip.w = std::max(0.f, right - c.clip.x), c.clip.h = std::max(0.f, bottom - c.clip.y);
}
void popClip(CheckScene& s) {
  PreviewCanvas& c = *static_cast<PreviewCanvas*>(s.renderer);
  c.clip = c.clips.back(), c.clips.pop_back();
}

void bigEndian(std::vector<uint8_t>& out, uint32_t v) {
  out.push_back(v >> 24), out.push_back(v >> 16), out.push_back(v >> 8), out.push_back(v);
}
uint32_t crc32(const uint8_t* data, size_t size, uint32_t crc = 0) {
  crc = ~crc;
  for (size_t i = 0; i < size; i++) {
    crc ^= data[i];
    for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xedb88320 & (0 - (crc & 1)));
  }
  return ~crc;
}
void chunk(std::vector<uint8_t>& out, const char type[4], const std::vector<uint8_t>& data) {
  bigEndian(out, uint32_t(data.size()));
  size_t at = out.size();
  out.insert(out.end(), type, type + 4);
  out.insert(out.end(), data.begin(), data.end());
  bigEndian(out, crc32(out.data() + at, data.size() + 4));
}

bool writePng(const std::string& path, const PreviewCanvas& c) {
  std::vector<uint8_t> raw;
  for (int y = 0; y < PreviewCanvas::H; y++) {
    raw.push_back(0);
    raw.insert(raw.end(), c.pixels.begin() + y * PreviewCanvas::W * 4, c.pixels.begin() + (y + 1) * PreviewCanvas::W * 4);
  }
  std::vector<uint8_t> z{0x78, 0x01};
  uint32_t a = 1, b = 0;
  for (size_t at = 0; at < raw.size();) {
    size_t n = std::min<size_t>(65535, raw.size() - at);
    z.push_back(at + n == raw.size() ? 1 : 0);
    z.push_back(n & 255), z.push_back(n >> 8), z.push_back((~n) & 255), z.push_back((~n >> 8) & 255);
    z.insert(z.end(), raw.begin() + at, raw.begin() + at + n);
    for (size_t i = at; i < at + n; i++) a = (a + raw[i]) % 65521, b = (b + a) % 65521;
    at += n;
  }
  bigEndian(z, (b << 16) | a);
  std::vector<uint8_t> png{137, 80, 78, 71, 13, 10, 26, 10}, header;
  bigEndian(header, PreviewCanvas::W), bigEndian(header, PreviewCanvas::H);
  header.insert(header.end(), {8, 6, 0, 0, 0});
  chunk(png, "IHDR", header), chunk(png, "IDAT", z), chunk(png, "IEND", {});
  FILE* file = fopen(path.c_str(), "wb");
  if (!file) return false;
  bool ok = fwrite(png.data(), 1, png.size(), file) == png.size();
  fclose(file);
  return ok;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    fprintf(stderr, "usage: scene_preview <scene.json> <output.png> [textScale]\n");
    return 2;
  }
  float scale = argc > 3 ? strtof(argv[3], nullptr) : 1.4f;
  yyjson_read_err error{};
  yyjson_doc* doc = yyjson_read_file(argv[1], 0, nullptr, &error);
  if (!doc) {
    fprintf(stderr, "%s: %s\n", argv[1], error.msg);
    return 1;
  }
  CheckScene s;
  s.source = argv[1], s.scale = scale;
  s.screen = Rect{0, 0, 480 / scale, 360 / scale}, s.parent = s.screen;
  yyjson_val* root = yyjson_doc_get_root(doc);
  size_t i, n;
  yyjson_val *k, *v;
  yyjson_obj_foreach(yyjson_obj_get(root, "vars"), i, n, k, v)
    if (yyjson_is_num(v)) s.vars[yyjson_get_str(k)] = float(yyjson_get_num(v));
  yyjson_obj_foreach(yyjson_obj_get(root, "palette"), i, n, k, v)
    if (yyjson_is_str(v)) s.palette[yyjson_get_str(k)] = yyjson_get_str(v);
  PreviewCanvas canvas;
  canvas.scale = scale;
  s.renderer = &canvas, s.render = renderNode, s.clip = pushClip, s.unclip = popClip;
  drawChildren(s, yyjson_obj_get(root, "components"), s.parent, nullptr, false);
  bool ok = writePng(argv[2], canvas);
  yyjson_doc_free(doc);
  if (!ok) {
    fprintf(stderr, "cannot write %s\n", argv[2]);
    return 1;
  }
  printf("%s: 480x360\n", argv[2]);
  return 0;
}
