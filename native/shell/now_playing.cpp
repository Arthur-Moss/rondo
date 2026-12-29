// Now Playing: a solid, artwork-tinted stage with the names on the left, a framed cover on the right
// and a dedicated transport deck below. Like an iPod the wheel is volume. Center switches to the
// lyrics and back; holding center opens options (scrub with the wheel, up next, shuffle, repeat);
// holding Next/Prev scrubs faster the longer it is held (Scrubber).
//
// The layout is our first visual iteration on Rondo's native screen: playback, input and metadata
// behavior stay as upstream; only the presentation and its cover-cache size differ.
#include <math.h>
#include <string.h>

#include <pthread.h>
#include <sys/resource.h>

#include <algorithm>
#include <unordered_map>

#include "../core/lyrics.h"
#include "app.h"
#include "downloads.h"
#include "lyrics_view.h"
#include "music_list.h"
#include "podcasts.h"
#include "rss.h"
#include "screens.h"
#include "scrub.h"

namespace rondo::shell {

void progressBar(Env& e, Rect r, Color track, Color played, float fraction, int thumbDp, int barDp, float marker,
                 Color bufferedColor, float buffered) {
  fraction = std::max(0.f, std::min(1.f, fraction));
  float bar = e.dpf(float(barDp)), rad = e.dpf(float(thumbDp)) / 2;
  float left = std::max(rad, e.dpf(6)), right = r.w - left;
  float top = (r.h - bar) / 2;
  float x = left + (right - left) * fraction;
  auto pill = [&](float x0, float x1, Color c) {
    float w = x1 - x0;
    if (w <= 0) return;
    e.c.shape({r.x + x0, r.y + top, w, bar}, std::min(bar / 2, w / 2), c);
  };
  auto circle = [&](float cx, float rr, Color c) {
    e.c.shape({r.x + cx - rr, r.y + r.h / 2 - rr, 2 * rr, 2 * rr}, rr, c);
  };
  pill(left, right, track);
  if (bufferedColor) {
    float bx = left + (right - left) * std::max(std::max(0.f, std::min(1.f, buffered)), fraction);
    if (bx > x) e.c.fill({r.x + x, r.y + top, bx - x, bar}, bufferedColor);
  }
  pill(left, x, played);
  if (rad > 0) circle(x, rad, played);
  if (marker >= 0) {  // the scrub target: a larger white ring with a red center
    float mx = left + (right - left) * std::min(1.f, marker);
    float base = std::max(rad, e.dpf(6));
    circle(mx, base * 1.25f, rgb(0xffffff));
    circle(mx, base * 0.7f, e.p.red);
  }
}

// ScrubBubble (scrub.h)
void drawScrubBubble(Env& e, float w, float h, int64_t target, int64_t from) {
  Label t = label(e, formatTime(int(target / 1000)), 26, true);
  int64_t d = target - from;
  std::string delta = tr("nowPlaying.centerToJump", {{"delta", (d >= 0 ? "+" : "\xe2\x88\x92") + formatTime(int(std::llabs(d) / 1000))}});
  Label dl = label(e, delta, 14, false);
  int padX = e.dp(16), padY = e.dp(8), inner = std::max(t.w, dl.w);
  int bw = inner + 2 * padX, bh = padY + t.h + e.dp(2) + dl.h + padY;
  float x = float((int(w) - bw) / 2), y = float((int(h) - bh) / 2);
  e.c.layer(7);
  e.c.shape({x, y, float(bw), float(bh)}, e.dpf(10), 0xe6141414);
  drawLabel(e, t, x + padX + float((inner - t.w) / 2), y + padY, 0xffffffff);
  drawLabel(e, dl, x + padX + float((inner - dl.w) / 2), y + padY + t.h + e.dp(2), e.p.darkMuted);
}

// VolumeOverlay: a 230 x 50 panel in the middle of the screen, the icon, the level as a bar, the number.
void App::drawVolume(Env& e, float W, float H) {
  int pw = e.dp(230), ph = e.dp(50);
  float px = float((int(W) - pw) / 2), py = float((int(H) - ph) / 2);
  e.c.layer(7);
  e.c.shape({px, py, float(pw), float(ph)}, e.dpf(10), 0xeb212121);
  int pad = e.dp(14), icon = e.dp(22), labelW = e.dp(30);
  float ix = px + pad;
  e.icons.draw(e.c, Icon::Volume, {ix, py + float((ph - icon) / 2), float(icon), float(icon)}, rgb(0xffffff));
  float bx = ix + icon + e.dp(10);
  float bw = px + pw - pad - labelW - e.dp(8) - bx;
  int bh = e.dp(14);
  progressBar(e, {bx, py + float((ph - bh) / 2), bw, float(bh)}, e.p.darkTrack, rgb(0xffffff),
              volumeMax_ > 0 ? float(volumeLevel_) / volumeMax_ : 0, 0, 5);
  char n[8];
  snprintf(n, sizeof(n), "%d", volumeLevel_);
  Label l = label(e, n, 15, true);
  float lx = bx + bw + e.dp(8);
  drawLabel(e, l, lx + labelW - l.w, py + float((ph - l.h) / 2), rgb(0xffffff));
  e.c.layer(0);
}

namespace {
constexpr Color white = 0xffffffff;
inline Color whiteA(int a) { return uint32_t(a) << 24 | 0xffffff; }
}  // namespace

SongInfo songInfo(const std::string& path) {
  SongInfo s;
  if (isStream(path)) {
    if (const Item* it = streamItem(path)) s.title = it->title, s.subtitle = it->subtitle;
    return s;
  }
  if (const Book* b = g_library.bookOf(path)) {  // an audiobook's file: the book (the main menu, the dashboard)
    s.title = b->title;
    s.subtitle = b->author;
    return s;
  }
  if (const Track* t = g_library.find(path)) {
    s.title = t->title;
    s.subtitle = t->artist;
    if (!t->album.empty()) s.subtitle += (s.subtitle.empty() ? "" : " \xc2\xb7 ") + t->album;
  } else {
    size_t slash = path.rfind('/');
    s.title = path.substr(slash == std::string::npos ? 0 : slash + 1);
  }
  return s;
}
std::pair<std::string, std::string> firstAndRest(const std::string& subtitle) {
  static const std::string dot = " \xc2\xb7 ";
  size_t at = subtitle.find(dot);
  if (at == std::string::npos) return {subtitle, ""};
  return {subtitle.substr(0, at), subtitle.substr(at + dot.size())};
}

// SkRGBToHSV and SkHSVToColor, as Color.RGBToHSV and Color.HSVToColor call them
static void rgbToHsv(int r, int g, int b, float hsv[3]) {
  int mn = std::min(r, std::min(g, b)), mx = std::max(r, std::max(g, b)), delta = mx - mn;
  hsv[2] = mx / 255.f;
  if (delta == 0) {
    hsv[0] = hsv[1] = 0;
    return;
  }
  hsv[1] = float(delta) / mx;
  float h = r == mx ? float(g - b) / delta : g == mx ? 2 + float(b - r) / delta : 4 + float(r - g) / delta;
  h *= 60;
  if (h < 0) h += 360;
  hsv[0] = h;
}
static Color hsvToColor(const float hsv[3]) {
  float s = std::max(0.f, std::min(1.f, hsv[1])), v = std::max(0.f, std::min(1.f, hsv[2]));
  int vb = int(lroundf(v * 255));
  if (fabsf(s) < 1.f / 4096) return rgb(uint32_t(vb) << 16 | uint32_t(vb) << 8 | uint32_t(vb));
  float hx = hsv[0] < 0 || hsv[0] >= 360 ? 0 : hsv[0] / 60;
  float w = floorf(hx), f = hx - w;
  int p = int(lroundf((1 - s) * v * 255)), q = int(lroundf((1 - s * f) * v * 255)), t = int(lroundf((1 - s * (1 - f)) * v * 255));
  int r, g, b;
  switch (int(w)) {
    case 0: r = vb, g = t, b = p; break;
    case 1: r = q, g = vb, b = p; break;
    case 2: r = p, g = vb, b = t; break;
    case 3: r = p, g = q, b = vb; break;
    case 4: r = t, g = p, b = vb; break;
    default: r = vb, g = p, b = q; break;
  }
  return rgb(uint32_t(r) << 16 | uint32_t(g) << 8 | uint32_t(b));
}

namespace {
// the clock's width before the icons: the date (unless hidden), the time, and their gaps
int clockWidth(Env& e, bool hideDate) {
  const Status& st = g_app->status();
  if (st.time.empty()) return 0;
  int w = label(e, st.time, 10, true).w + e.dp(7);
  if (!hideDate && !st.date.empty()) w += label(e, st.date, 10, false).w + e.dp(4);
  return w;
}
}  // namespace

float statusIconsWidth(Env& e, bool showWifi, bool hidePercent, bool hideDate) {
  char pct[8];
  snprintf(pct, sizeof(pct), "%d%%", int(floorf(g_app->status().battery * 100 + 0.5f)));
  int pw = hidePercent ? -e.dp(3) : label(e, pct, 10, true).w;
  int bolt = g_app->status().charging ? Icons::chargeRoom(float(e.dp(18)), float(e.dp(11))) : 0;
  return float(clockWidth(e, hideDate) + (showWifi ? e.dp(11) + e.dp(5) : 0) + pw + e.dp(3) + bolt + e.dp(18));
}

float statusIconsFit(Env& e, float left, float right, int rowH, Color c, bool showWifi) {
  bool hideDate = right - statusIconsWidth(e, showWifi) < left;
  bool hidePercent = hideDate && right - statusIconsWidth(e, showWifi, false, true) < left;
  return statusIcons(e, right, rowH, c, showWifi, hidePercent, hideDate);
}

float batteryIcon(Env& e, float right, int rowH, Color c) {
  int bw = e.dp(18), bh = e.dp(11);
  bool charging = g_app->status().charging;
  e.icons.battery(e.c, {right - bw, float((rowH - bh) / 2), float(bw), float(bh)}, c, g_app->status().battery, charging);
  return right - bw - (charging ? Icons::chargeRoom(float(bw), float(bh)) : 0);
}

float statusIcons(Env& e, float right, int rowH, Color c, bool showWifi, bool hidePercent, bool hideDate) {
  const Status& st = g_app->status();
  char pct[8];
  snprintf(pct, sizeof(pct), "%d%%", int(floorf(st.battery * 100 + 0.5f)));
  Label pl = label(e, hidePercent ? "" : pct, 10, true);
  if (hidePercent) pl.w = -e.dp(3);  // the percentage and its margin gone
  int wifi = showWifi ? e.dp(11) + e.dp(5) : 0, bw = e.dp(18), bh = e.dp(11);
  int bolt = st.charging ? Icons::chargeRoom(float(bw), float(bh)) : 0;
  int gw = wifi + pl.w + e.dp(3) + bolt + bw, gh = std::max({showWifi ? e.dp(11) : 0, pl.h, bh});
  float gx = right - gw, gy = float((rowH - gh) / 2);
  float left = gx;  // the whole group's left edge, the clock's when it shows
  // the clock before them: the date, then the time
  if (!st.time.empty()) {
    Label tl = label(e, st.time, 10, true);
    left = gx - e.dp(7) - tl.w;
    drawLabel(e, tl, left, float((rowH - tl.h) / 2), c);
    if (!hideDate && !st.date.empty()) {
      Label dl = label(e, st.date, 10, false);
      left -= e.dp(4) + dl.w;
      drawLabel(e, dl, left, float((rowH - dl.h) / 2), c);
    }
  }
  if (showWifi) {
    int s = e.dp(11);
    e.c.pushAlpha(st.online ? 1 : 0.3f);
    e.icons.draw(e.c, Icon::Wifi, {gx, gy + float((gh - s) / 2), float(s), float(s)}, c);
    e.c.popAlpha();
  }
  if (!hidePercent) drawLabel(e, pl, gx + wifi, gy + float((gh - pl.h) / 2), c);
  e.icons.battery(e.c, {gx + wifi + pl.w + e.dp(3) + bolt, gy + float((gh - bh) / 2), float(bw), float(bh)}, c, st.battery, st.charging);
  return left;
}

bool artColor(Env& e, const std::string& path, int sourcePx, Color* out, int sourceH) {
  static std::unordered_map<std::string, Color> known;
  std::string key = path + '\n' + std::to_string(sourcePx) + 'x' + std::to_string(sourceH);
  auto it = known.find(key);
  if (it != known.end()) return *out = it->second, true;
  // the artwork as the view decodes it, then Bitmap.createScaledBitmap(bitmap, 12, 12, true)
  int source = sourceH > 0 && sourceH != sourcePx ? sourcePx | sourceH << 12 : sourcePx;  // ui/image.cpp's encoding
  const uint8_t* px = e.covers.pixels(path, 12, 12, -source);
  if (!px) return false;
  long r = 0, g = 0, b = 0;
  for (int i = 0; i < 144; i++) r += px[i * 4], g += px[i * 4 + 1], b += px[i * 4 + 2];
  float hsv[3];
  rgbToHsv(int(r / 144), int(g / 144), int(b / 144), hsv);
  hsv[1] = std::min(hsv[1] * 1.4f, 0.85f);
  hsv[2] = std::max(0.35f, std::min(hsv[2], 0.6f));
  Color c = hsvToColor(hsv);
  known[key] = c;
  *out = c;
  return true;
}

namespace {
std::string upperExt(const std::string& path) {
  size_t dot = path.rfind('.');
  std::string x = dot == std::string::npos ? path : path.substr(dot + 1);
  for (char& c : x) c = char(toupper((unsigned char)c));
  return x;
}

// Reads lyrics off the drawing thread: reaching a FLAC's tags past its cover takes about 40 ms on the card.
class LyricsLoader {
 public:
  void request(const std::string& path) {
    pthread_mutex_lock(&mu_);
    want_ = path;
    if (!started_) {
      started_ = true;
      pthread_t t;
      pthread_create(&t, nullptr, run, this);
      pthread_detach(t);
    }
    pthread_cond_signal(&cv_);
    pthread_mutex_unlock(&mu_);
  }
  // the lyrics read for `path`, once they are
  bool take(const std::string& path, Lyrics* out) {
    pthread_mutex_lock(&mu_);
    bool ok = ready_ && donePath_ == path;
    if (ok) *out = std::move(done_), ready_ = false;
    pthread_mutex_unlock(&mu_);
    return ok;
  }

 private:
  static void* run(void* self) {
    setpriority(PRIO_PROCESS, 0, 10);
    auto* l = static_cast<LyricsLoader*>(self);
    pthread_mutex_lock(&l->mu_);
    for (;;) {
      while (l->want_.empty()) pthread_cond_wait(&l->cv_, &l->mu_);
      std::string path = l->want_;
      l->want_.clear();
      pthread_mutex_unlock(&l->mu_);
      Lyrics found = lyricsForFile(path);
      pthread_mutex_lock(&l->mu_);
      l->done_ = std::move(found);
      l->donePath_ = path;
      l->ready_ = true;
    }
    return nullptr;
  }
  pthread_mutex_t mu_ = PTHREAD_MUTEX_INITIALIZER;
  pthread_cond_t cv_ = PTHREAD_COND_INITIALIZER;
  bool started_ = false, ready_ = false;
  std::string want_, donePath_;
  Lyrics done_;
};
LyricsLoader g_lyricsLoader;

class NowPlayingScreen : public Screen {
 public:
  // Opening Now Playing starts on playback unless the user explicitly chose automatic lyrics.
  // Center still toggles lyrics for this visit; "Open lyrics automatically" controls every new one.
  explicit NowPlayingScreen(bool forcePlayback = false) {
    showLyrics(forcePlayback ? false : g_config.behavior.lyricsOnOpen);
    // an audiobook: the chapter playing is what the bar and the scrubber cover
    scrub_.range = [](int64_t& lo, int64_t& hi) {
      PlayerState s = g_player.state();
      BookView v = bookView(s, s.positionMs);
      if (!v.b) return false;
      lo = v.lo, hi = v.hi;
      return true;
    };
  }
  std::string title() const override { return tr("menu.nowPlaying"); }
  bool statusBar() const override { return false; }

  bool onAction(Action a, int steps) override {
    if (options_) {
      int n = int(options().size());
      switch (a) {
        case Action::Up: cursor_ = (cursor_ + n - 1) % n; break;
        case Action::Down: cursor_ = (cursor_ + 1) % n; break;
        case Action::Select: chooseOption(); break;
        case Action::Back:
        case Action::LongSelect: options_ = false; break;
        default: return false;
      }
      return true;
    }
    bool scrubbing = scrub_.active;
    switch (a) {
      case Action::Up:
      case Action::Down: {
        int dir = a == Action::Down ? 1 : -1;
        if (scrubbing) scrub_.turn(dir, steps);
        else if (lyricsOn() && lyrics_.scrollable()) lyrics_.scrollBy(dir * steps);
        else g_app->changeVolume(dir);
        return true;
      }
      case Action::Select:
        // center: Now Playing <-> lyrics (or, while scrubbing, jump); an audiobook's: its chapters
        if (scrubbing) scrub_.commit();
        else if (const BookPlay* b = bookNow()) {
          if (!b->skips) g_app->push(makeChapters(b->key, true));
        } else showLyrics(!lyricsOn());
        return true;
      case Action::LongSelect:
        scrub_.cancel();
        cursor_ = 0;
        options_ = true;
        return true;
      case Action::Back:
        if (scrubbing) {
          scrub_.cancel();
          return true;
        }
        if (lyricsOn() && !bookNow()) {
          showLyrics(false);
          return true;
        }
        return false;
      case Action::Next:
        if (!scrubbing) {
          hintDir_ = 1, hintAt_ = now_ns();  // the next song comes in from the right
          return false;
        }
        scrub_.jump(+1);
        return true;
      case Action::Prev:
        if (!scrubbing) {
          hintDir_ = -1, hintAt_ = now_ns();  // the one before, from the left
          return false;
        }
        scrub_.jump(-1);
        return true;
      case Action::LongNext: scrub_.hold(+1); return true;
      case Action::LongPrev: scrub_.hold(-1); return true;
      case Action::SeekEnd: scrub_.commit(); return true;
      default: return false;
    }
  }

  bool tick(int64_t now) override {
    now_ = now;
    bool changed = scrub_.tick(now);
    if (artMissing_ && now - artTried_ >= 3000 * kMs) artTried_ = now, changed = true;  // draw: ask again
    PlayerState s = g_player.state();
    // A song change starts its slide here, before the loop asks step() whether anything moves, and a
    // slide under way counts as a change: noticed only in draw() (the player names the new song a moment
    // after the press's frame asked), the slide's first frame was its last until the loop's next look
    // 250 ms later, and most of the 320 ms slide was gone by then: the cover jumped instead of sliding.
    noticeChange(s.index >= 0 ? std::string(s.path) : std::string(), s);
    if (changing(now)) changed = true;
    Shown v = shownOf(s);
    if (!(v == shown_)) changed = true;
    if (chapterChanging(now)) changed = true;
    if (lyricsOn() && !bookNow()) {
      std::string path = s.index >= 0 ? std::string(s.path) : std::string();
      if (path != lyricsFor_) loadLyrics(path), changed = true;  // the next song
      Lyrics found;
      if (loadPending_ && g_lyricsLoader.take(lyricsFor_, &found)) {
        loadPending_ = false;
        remember(lyricsFor_, found);
        lyrics_.show(found);
        changed = true;
      }
      if (lyrics_.layoutSome(3 * kMs)) changed = true;
      changed |= lyrics_.update(PlayerHost::positionAt(s, now), s.durationMs, now);
    }
    return changed;
  }
  bool step(float) override {
    int64_t now = now_ns();
    return changing(now) || chapterChanging(now) || (lyricsOn() && !bookNow() && lyrics_.animating(now_));
  }
  int64_t wakeAt() const override {
    int64_t t = scrub_.deadline();
    auto sooner = [&](int64_t w) { if (w && (!t || w < t)) t = w; };
    if (artMissing_) sooner(artTried_ + 3000 * kMs);
    // Next or Previous just sent: looked at every frame until the player names the new song (it does
    // within milliseconds); then the slide's frames, without a pause. Noticed while a frame was drawn
    // (after the loop had asked whether anything moves), the slide waited for the loop's next look,
    // 250 ms later: most of its 320 ms were gone, and the cover jumped instead of sliding.
    if (hintAt_ && now_ns() - hintAt_ < 1000 * kMs) sooner(now_ns() + 4 * kMs);
    if (changing(now_ns()) || chapterChanging(now_ns())) sooner(now_ns());
    if (lyricsOn() && !bookNow()) {
      if (loadPending_) sooner(now_ns() + 20 * kMs);  // the loader's answer
      if (lyrics_.layingOut()) sooner(now_ns());  // the next slice of the layout
      PlayerState s = g_player.state();
      int64_t now = now_ns();
      if (s.playing) sooner(lyrics_.wakeAt(PlayerHost::positionAt(s, now), now));
    }
    return t;
  }

  void draw(Env& e, float w, float h) override {
    PlayerState s = g_player.state();
    shown_ = shownOf(s);
    std::string path = s.index >= 0 ? std::string(s.path) : std::string();
    noticeChange(path, s);
    float t = changeT(e.now);  // 1: no track change under way
    const BookPlay* book = bookNow();

    // A quiet, solid-color stage replaces the stock blurred-artwork screen. The artwork still gives
    // the backdrop a little of its color, but the information hierarchy no longer depends on it.
    Color stage = rgb(0x252a33);
    if (!path.empty()) {
      Color fromArt = stage;
      if (artColor(e, artOf(path, 300), e.dp(98), &fromArt)) stage = mix(rgb(0x252a33), fromArt, 0.24f);
    }
    const Color ink = rgb(0xf5f2ea), muted = rgb(0xa7adb8), accent = rgb(0xf2b84b);
    e.c.layer(0);
    e.c.fillGradient({0, 0, w, h}, stage, rgb(0x0d1015));
    e.c.fill({0, 0, e.dpf(2), h}, accent);

    if (lyricsOn() && !book) {
      drawLyricsPage(e, w, h, s, path);
      if (scrub_.active) drawScrubBubble(e, w, h, scrub_.target, scrub_.from);
      if (options_) drawOptions(e, w, h, s);
      e.c.layer(0);
      return;
    }

    const int headH = e.dp(26), deckH = e.dp(50), margin = e.dp(12);
    const int deckY = int(h) - deckH;
    int art = std::min(e.dp(132), int(h) - headH - deckH - e.dp(20));
    art = std::max(art, e.dp(72));
    float ax = w - margin - art, ay = float(headH + e.dp(7));
    Rect ar{ax, ay, float(art), float(art)};
    float mx = float(margin), my = float(headH + e.dp(8));
    float cw = std::max(e.dpf(64), ax - e.dp(12) - mx);

    // ---- slim header: the section, queue position and live device state ----
    e.c.layer(1);
    e.c.fill({mx, float(headH - 1), w - 2 * mx, 1}, 0x24ffffff);
    e.c.layer(4);
    Label np = label(e, tr("nowPlaying.header"), 10, true);
    drawLabel(e, np, mx, float((headH - np.h) / 2), accent);
    float iconsLeft = statusIcons(e, w - margin, headH, whiteA(185));
    int64_t shownPos = scrub_.active ? scrub_.target : s.positionMs;
    BookView bv = bookView(s, shownPos);
    noticeChapter(bv);
    if (bv.b && !bv.b->skips && bv.chapter >= 0) {
      std::string pos = tr("book.np.chapterOf", {{"number", bv.chapter + 1}, {"total", bv.b->chapters.size()}});
      float px = mx + np.w + e.dp(8);
      Label pl = label(e, pos, 10, false, std::max(0.f, iconsLeft - px));
      drawLabel(e, pl, px, float((headH - pl.h) / 2), whiteA(145));
    } else if (s.count > 1 && !bv.b) {
      std::string pos = tr("nowPlaying.position", {{"pos", s.index + 1}, {"total", s.count}});
      float px = mx + np.w + e.dp(8);
      Label pl = label(e, pos, 10, false, std::max(0.f, iconsLeft - px));
      drawLabel(e, pl, px, float((headH - pl.h) / 2), whiteA(145));
    }

    // ---- left information column: source badge, then the recording's names ----
    std::string source = path.empty()     ? ""
                         : book           ? tr("book.left", {{"time", listenTime(std::max<int64_t>(0, book->lengthMs - bookMsOf(book->fileMs, {s.index, shownPos})), bv.speed)}})
                         : isStream(path) ? tr("nowPlaying.streaming", {{"codec", s.codec[0] ? s.codec : "AAC"}})
                                          : tr("nowPlaying.fromLibrary", {{"format", upperExt(path)}});
    if (!source.empty()) {
      Label src = label(e, source, 9, true, cw - e.dp(12));
      float sh = float(e.dp(16));
      e.c.layer(2);
      e.c.shape({mx, my, src.w + float(e.dp(12)), sh}, sh / 2, 0x18ffffff);
      e.c.layer(4);
      drawLabel(e, src, mx + e.dp(6), my + float((int(sh) - src.h) / 2), whiteA(175));
    }

    float cy = my + e.dp(23);
    auto songText = [&](const std::string& p, float dx, float alpha) {
      SongInfo song = p.empty() ? SongInfo{tr("nowPlaying.nothingPlaying"), ""} : songInfo(p);
      if (book && !p.empty() && std::find(book->paths.begin(), book->paths.end(), p) != book->paths.end())
        song = {book->title, book->author};
      auto parts = firstAndRest(song.subtitle);
      float y = cy;
      e.c.pushAlpha(alpha);
      for (const Label& l : wrap(e, song.title, 20, true, cw, 2)) {
        drawLabel(e, l, mx + dx, y, ink);
        y += l.h;
      }
      Label artist = label(e, parts.first, 13, false, cw);
      y += e.dp(5);
      drawLabel(e, artist, mx + dx, y, whiteA(225));
      y += artist.h + e.dp(3);
      Label album = label(e, parts.second, 11, false, cw);
      drawLabel(e, album, mx + dx, y, muted);
      e.c.popAlpha();
    };
    float ease = t < 1 ? 1.f - (1.f - t) * (1.f - t) * (1.f - t) : 1.f;
    float shift = float(e.dp(20));
    if (t < 1) {
      e.c.pushClip({mx, cy, cw, std::max(0.f, float(deckY) - cy - e.dp(30))});
      songText(fromPath_, -changeDir_ * ease * shift, std::max(0.f, 1 - ease / 0.4f));
      songText(path, changeDir_ * (1 - ease) * shift, std::max(0.f, (ease - 0.4f) / 0.6f));
      e.c.popClip();
    } else {
      songText(path, 0, 1);
    }
    if (t >= 1) warmNeighbors(e, s, art, cw);

    // ---- right artwork card: an offset amber mat, a crisp cover and a state badge ----
    float radius = e.dpf(10);
    e.c.layer(1);
    e.c.shape({ar.x + e.dp(4), ar.y + e.dp(5), ar.w, ar.h}, radius, withAlpha(accent, 0.42f));
    e.c.layer(3);
    e.c.shape(ar, radius, 0x24ffffff);
    int note = e.dp(42);
    e.icons.draw(e.c, book ? Icon::Book : Icon::Note,
                 {ar.x + float((art - note) / 2), ar.y + float((art - note) / 2), float(note), float(note)}, whiteA(105));
    e.c.layer(4);
    e.c.pushClip(ar);
    if (t < 1 && !fromPath_.empty()) {
      float a = 0;
      if (const Texture* tx = e.covers.get(artOf(fromPath_, 400), art, art, 0, e.now, &a, 3 * 1000 * kMs))
        e.c.image(*tx, {ar.x - changeDir_ * ease * art, ar.y, ar.w, ar.h}, {0, 0, 1, 1}, radius,
                  withAlpha(white, a * (1 - ease * 0.6f)));
    }
    if (!path.empty()) {
      float a = 0;
      if (const Texture* tx = e.covers.get(artOf(path, 400), art, art, 0, e.now, &a, 3 * 1000 * kMs)) {
        float dx = t < 1 ? changeDir_ * (1 - ease) * art : 0;
        e.c.image(*tx, {ar.x + dx, ar.y, ar.w, ar.h}, {0, 0, 1, 1}, radius, withAlpha(white, a));
        artMissing_ = false;
      } else {
        artMissing_ = isStream(path);
      }
    } else {
      artMissing_ = false;
    }
    e.c.popClip();
    float badge = e.dp(24), bi = e.dp(10);
    Rect br{ar.right() - badge + e.dp(3), ar.bottom() - badge + e.dp(3), badge, badge};
    e.c.layer(5);
    e.c.shape(br, badge / 2, rgb(0x11151b));
    e.c.layer(6);
    e.icons.draw(e.c, s.playing ? Icon::Play : Icon::Pause,
                 {br.x + (badge - bi) / 2, br.y + (badge - bi) / 2, bi, bi}, accent);

    // Playback modes live beneath the cover rather than competing with the song's names.
    float modesY = ar.bottom() + e.dp(7), modeX = ax;
    int iconW = e.dp(15), iconH = e.dp(13);
    if (!book) {
      e.c.layer(5);
      e.icons.draw(e.c, Icon::Shuffle, {modeX, modesY, float(iconW), float(iconH)}, s.shuffle ? accent : whiteA(80));
      modeX += iconW + e.dp(12);
      e.icons.draw(e.c, Icon::Repeat, {modeX, modesY, float(iconW), float(iconH)}, s.repeat ? accent : whiteA(80));
      modeX += iconW + e.dp(8);
    } else if (bv.speed != 100) {
      Label sp = label(e, speedLabel(bv.speed), 9, true);
      float bw = sp.w + e.dp(8), bh = e.dpf(15);
      e.c.layer(3);
      e.c.shape({modeX, modesY, bw, bh}, e.dpf(4), accent);
      e.c.layer(5);
      drawLabel(e, sp, modeX + e.dp(4), modesY + float((int(bh) - sp.h) / 2), rgb(0x11151b));
      modeX += bw + e.dp(8);
    }
    std::string sleep = sleepMark();
    if (!sleep.empty()) {
      int moon = e.dp(11);
      e.c.layer(5);
      e.icons.draw(e.c, Icon::Moon, {modeX, modesY + float((iconH - moon) / 2), float(moon), float(moon)}, whiteA(150));
      modeX += moon + e.dp(3);
      Label sl = label(e, sleep, 10, false, std::max(0.f, ar.right() - modeX));
      drawLabel(e, sl, modeX, modesY + float((iconH - sl.h) / 2), whiteA(150));
    }

    // ---- bottom of the information column: the next song or current book chapter ----
    if (book) {
      float ct = chapterT(e.now), ce = 1.f - (1.f - ct) * (1.f - ct);
      e.c.pushAlpha(ct < 1 ? std::max(0.f, (ce - 0.3f) / 0.7f) : 1.f);
      float slideX = ct < 1 ? chapterDir_ * (1 - ce) * float(e.dp(16)) : 0;
      if (!book->skips && bv.chapter >= 0) {
        Label nl = label(e, chapterName(*book, bv.chapter), 11, false, cw);
        float ny = deckY - e.dp(8) - nl.h;
        drawLabel(e, nl, mx + slideX, ny, whiteA(220));
        std::string left = tr("book.np.leftInChapter", {{"time", listenTime(std::max<int64_t>(0, bv.hi - shownPos), bv.speed)}});
        Label up = label(e, left, 9, true, cw);
        drawLabel(e, up, mx + slideX, ny - e.dp(2) - up.h, accent);
      }
      e.c.popAlpha();
    } else {
      std::string next = "\xe2\x80\x94";
      if (s.nextIndex >= 0 && s.nextIndex < int(g_player.queue().size())) {
        SongInfo n = songInfo(g_player.queue()[size_t(s.nextIndex)]);
        std::string by = firstAndRest(n.subtitle).first;
        next = n.title;
        if (!by.empty()) next = next.empty() ? by : next + " \xc2\xb7 " + by;
      }
      Label nl = label(e, next, 11, false, cw);
      float ny = deckY - e.dp(8) - nl.h;
      Label up = label(e, tr("nowPlaying.upNextHeader"), 9, true);
      drawLabel(e, up, mx, ny - e.dp(2) - up.h, accent);
      drawLabel(e, nl, mx, ny, whiteA(210));
    }

    // ---- dedicated transport deck: one continuous progress line and three aligned readouts ----
    e.c.layer(1);
    e.c.fill({0, float(deckY), w, float(deckH)}, 0xf214171d);
    e.c.fill({0, float(deckY), w, 1}, 0x30ffffff);
    int64_t d = s.durationMs;
    int64_t pos = scrub_.active ? scrub_.target : s.positionMs;
    int64_t barLo = bv.b ? bv.lo : 0, barLen = bv.b ? bv.hi - bv.lo : d;
    auto shown = [&](int64_t ms) { return bv.b ? (ms - barLo) * 100 / std::max(1, bv.speed) : ms; };
    float bx = mx, bw = w - 2 * mx;
    progressBar(e, {bx, float(deckY + e.dp(5)), bw, float(e.dp(10))}, whiteA(45), accent,
                barLen > 0 ? float(s.positionMs - barLo) / float(barLen) : 0, 7, 2, scrub_.fraction(d));

    Label el = label(e, formatTime(int(std::max<int64_t>(0, shown(pos)) / 1000)), 10, true);
    int64_t remain = bv.b ? std::max<int64_t>(0, shown(barLo + barLen) / 1000 - shown(pos) / 1000)
                          : std::max<int64_t>(0, d / 1000 - pos / 1000);
    Label rem = label(e, "-" + formatTime(int(remain)), 10, false);
    float timesY = deckY + e.dp(27);
    e.c.layer(5);
    drawLabel(e, el, bx, timesY, whiteA(210));
    drawLabel(e, rem, bx + bw - rem.w, timesY, whiteA(145));

    std::string state = scrub_.active ? tr("nowPlaying.scrubHint")
                        : s.buffering ? tr("nowPlaying.loading")
                        : s.playing   ? tr("nowPlaying.playing")
                                      : tr("nowPlaying.paused");
    int stateIcon = scrub_.active ? 0 : e.dp(9), gap = stateIcon ? e.dp(4) : 0;
    Label st = label(e, state, 10, true);
    float groupW = stateIcon + gap + st.w;
    float gx = bx + (bw - groupW) / 2;
    if (stateIcon) {
      e.icons.draw(e.c, s.playing ? Icon::Play : Icon::Pause,
                   {gx, timesY + (el.h - stateIcon) / 2, float(stateIcon), float(stateIcon)}, accent);
      gx += stateIcon + gap;
    }
    drawLabel(e, st, gx, timesY + float((el.h - st.h) / 2), ink);

    if (scrub_.active) {
      if (bv.b) drawScrubBubble(e, w, h, shown(scrub_.target), shown(scrub_.from));
      else drawScrubBubble(e, w, h, scrub_.target, scrub_.from);
    }
    if (options_) drawOptions(e, w, h, s);
    e.c.layer(0);
  }

 private:
  // the audiobook playing (b null: music), the chapter at `pos`, its part of the file and the speed
  struct BookView {
    const BookPlay* b = nullptr;
    int chapter = -1;
    int64_t lo = 0, hi = 0;
    int speed = 100;
  };
  static BookView bookView(const PlayerState& s, int64_t pos) {
    BookView v;
    v.b = s.index >= 0 ? bookNow() : nullptr;
    if (!v.b) return v;
    v.speed = s.speed > 0 ? s.speed : 100;
    v.chapter = chapterAt(v.b->chapters, {s.index, pos});
    if (!v.b->skips && v.chapter >= 0 && v.b->chapters[size_t(v.chapter)].file == s.index) {
      v.lo = v.b->chapters[size_t(v.chapter)].startMs;
      v.hi = v.b->chapters[size_t(v.chapter)].endMs;
    } else {
      v.lo = 0, v.hi = s.durationMs;
    }
    if (v.hi <= v.lo) v.hi = std::max(v.lo + 1, s.durationMs);
    return v;
  }
  // a chapter change: its name fades in from the side it comes from
  void noticeChapter(const BookView& v) {
    std::string key = v.b ? v.b->key : std::string();
    if (key != chapterBook_) {
      chapterBook_ = key, lastChapter_ = v.chapter;
      return;
    }
    if (v.chapter == lastChapter_) return;
    chapterDir_ = v.chapter > lastChapter_ ? 1 : -1;
    lastChapter_ = v.chapter;
    if (!scrub_.active) chapterAt_ = now_ns();
  }
  float chapterT(int64_t now) const { return chapterAt_ ? std::min(1.f, float(now - chapterAt_) / 300e6f) : 1.f; }
  bool chapterChanging(int64_t now) const { return chapterAt_ && now - chapterAt_ < 320 * kMs; }
  std::string chapterBook_;
  int lastChapter_ = -1, chapterDir_ = 1;
  int64_t chapterAt_ = 0;
  static bool& lyricsOn() {
    static bool on = false;  // the open screen's mode; the constructor resets it for each new visit
    return on;
  }
  void showLyrics(bool on) {
    lyricsOn() = on;
    if (on) {
      PlayerState s = g_player.state();
      loadLyrics(s.index >= 0 ? std::string(s.path) : std::string());
    }
  }
  void loadLyrics(const std::string& path) {
    if (path.empty()) {
      lyricsFor_.clear();
      loadPending_ = false;
      lyrics_.showMessage(tr("nowPlaying.nothingPlaying"));
      return;
    }
    if (path == lyricsFor_) return;
    lyricsFor_ = path;
    for (size_t i = 0; i < cache().size(); i++)
      if (cache()[i].first == path) {
        loadPending_ = false;
        // the most recently used last (LruCache): what is dropped is what went unused longest
        std::rotate(cache().begin() + long(i), cache().begin() + long(i) + 1, cache().end());
        lyrics_.show(cache().back().second);
        return;
      }
    lyrics_.showMessage(tr("lyrics.finding"));
    if (isStream(path)) return loadOnline(path);
    loadPending_ = true;
    g_lyricsLoader.request(path);
  }
  // a YouTube Music song: the server's /lyrics (LyricsSource.find), kept 30 minutes
  void loadOnline(const std::string& path) {
    const Item* it = streamItem(path);
    if (!it) return lyrics_.showMessage(tr("lyrics.none"));
    std::string q = "/lyrics?title=" + Api::escape(it->title) + "&artist=" + Api::escape(firstAndRest(it->subtitle).first);
    if (it->durationSec >= 0) q += "&duration=" + std::to_string(it->durationSec);
    q += "&id=" + Api::escape(it->id);
    requests_.get(q, 30 * 60000, [this, path, q](int status, const std::string& body) {
      if (path != lyricsFor_) return;
      Lyrics l;
      if (status == 200 && parseLyrics(body, l)) {
        remember(path, l);
        lyrics_.show(l);
        return;
      }
      lyricsFor_.clear();  // try again next time
      lyrics_.showMessage(!g_app->status().online ? tr("lyrics.needWifi")
                                                  : tr("lyrics.cantGet", {{"problem", httpProblem(status, q)}}));
    });
  }
  // LyricsSource's cache: 24 songs, least recently used dropped first
  static std::vector<std::pair<std::string, Lyrics>>& cache() {
    static std::vector<std::pair<std::string, Lyrics>> c;
    return c;
  }
  static void remember(const std::string& path, const Lyrics& l) {
    cache().push_back({path, l});
    if (cache().size() > 24) cache().erase(cache().begin());
  }

  // the lyrics page: a slim header with the song, the lyrics, a thin progress line
  void drawLyricsPage(Env& e, float w, float h, const PlayerState& s, const std::string& path) {
    e.c.layer(0);
    e.c.fill({0, 0, w, h}, 0x5a000000);  // extra dimming: lyrics must read on any artwork
    int headH = e.dp(32), art = e.dp(22);
    float ax = float(e.dp(12));
    Rect ar{ax, float((headH - art) / 2), float(art), float(art)};
    e.c.layer(5);
    e.c.shape(ar, e.dpf(3), whiteA(70));
    if (!path.empty()) {
      float a = 0;
      if (const Texture* t = e.covers.get(artOf(path, 0), art, art, 0, e.now, &a)) e.c.image(*t, ar, {0, 0, 1, 1}, e.dpf(3), withAlpha(white, a));
    }
    e.c.layer(6);
    Label tag = label(e, tr("lyrics.header"), 9, true);
    float tagX = w - e.dp(10) - tag.w;
    drawLabel(e, tag, tagX, float((headH - tag.h) / 2), whiteA(150));
    float nx = ax + art + e.dp(8), nw = tagX - e.dp(8) - nx;
    SongInfo song = path.empty() ? SongInfo{} : songInfo(path);
    Label t = label(e, song.title, 12, true, nw), a = label(e, firstAndRest(song.subtitle).first, 10, false, nw);
    float ny = float((headH - t.h - a.h) / 2);
    drawLabel(e, t, nx, ny, white);
    drawLabel(e, a, nx, ny + t.h, whiteA(170));
    int progH = e.dp(10), progB = e.dp(4), side = e.dp(6);
    Rect lr{0, float(headH), w, h - headH - progH - progB};
    int64_t pos = PlayerHost::positionAt(s, e.now);
    lyrics_.draw(e, lr, pos, s.durationMs);
    e.c.layer(5);
    progressBar(e, {float(side), lr.bottom(), w - 2 * side, float(progH)}, whiteA(60), white,
                s.durationMs > 0 ? float(s.positionMs) / s.durationMs : 0, 0, 2, scrub_.fraction(s.durationMs));
  }

  // what draw() shows, to tell whether a tick changed it
  struct Shown {
    std::string path;
    int index = -1, next = -1, count = 0, playing = 0, buffering = 0, shuffle = 0, repeat = 0;
    int64_t sec = -1, durSec = -1, bar = -1;
    bool scrubbing = false;
    std::string marks;  // the sleep timer's, an audiobook's speed, chapter and times left
    bool operator==(const Shown& o) const {
      return path == o.path && index == o.index && next == o.next && count == o.count && playing == o.playing &&
             buffering == o.buffering && shuffle == o.shuffle && repeat == o.repeat && sec == o.sec && durSec == o.durSec &&
             bar == o.bar && scrubbing == o.scrubbing && marks == o.marks;
    }
  };
  Shown shownOf(const PlayerState& s) const {
    Shown v;
    v.path = s.path, v.index = s.index, v.next = s.nextIndex, v.count = s.count, v.playing = s.playing;
    v.buffering = s.buffering, v.shuffle = s.shuffle, v.repeat = s.repeat;
    v.sec = (scrub_.active ? scrub_.target : s.positionMs) / 1000, v.durSec = s.durationMs / 1000;
    // the thumb moves a quarter pixel at a time: the bar is redrawn when it would move
    v.bar = s.durationMs > 0 ? s.positionMs * 4 * 452 / s.durationMs : 0;
    v.scrubbing = scrub_.active;
    v.marks = sleepMark();
    int64_t pos = scrub_.active ? scrub_.target : s.positionMs;
    BookView b = bookView(s, pos);
    if (b.b) {
      int64_t len = std::max<int64_t>(1, b.hi - b.lo);
      v.bar = (s.positionMs - b.lo) * 4 * 452 / len;
      v.sec = (pos - b.lo) * 100 / std::max(1, b.speed) / 1000;  // the times shown, at the speed
      v.marks += "|" + std::to_string(b.chapter) + "|" + std::to_string(b.speed) + "|" + std::to_string((b.hi - pos) / 60000) + "|" +
                 std::to_string((b.b->lengthMs - bookMsOf(b.b->fileMs, {s.index, pos})) / 60000) + "|" + b.b->key;
    }
    return v;
  }


  // the options panel: 190 units wide, four 28-unit rows, the chosen one white
  // the song on the card playing, else "": the one a rating is for
  static std::string ratable() {
    PlayerState s = g_player.state();
    std::string p = s.path;
    return s.video || p.empty() || isStream(p) || !g_library.find(p) ? std::string() : p;
  }
  // a streamed song (YouTube Music), to download: its row's item, else null
  static const Item* downloadable() {
    PlayerState s = g_player.state();
    return s.video || !isStream(s.path) ? nullptr : streamItem(s.path);
  }
  // The options: a song's (a card song also has its rating, center giving one star more, after five
  // none; a streamed one, Download) or an audiobook's, and the sleep timer for both
  // an episode (podcasts.h) also has Episodes up next when some wait, and Download while it streams
  enum class Opt { Scrub, UpNext, Shuffle, Repeat, Rating, Download, Sleep, Chapters, AddBookmark, Bookmarks, Speed, BackToMusic, EpisodesNext, EpisodeDownload };
  static bool episodeStreaming(const BookPlay* b) {
    PlayerState s = g_player.state();
    if (b && isRssKey(b->key)) return isStream(s.path) && downloadedRss(rssIdOf(b->key)).empty();  // the main menu's Podcasts'
    return b && isEpisodeKey(b->key) && isStream(s.path) && downloadedEpisode(episodeIdOf(b->key)).empty();
  }
  static std::vector<Opt> options() {
    std::vector<Opt> v{Opt::Scrub};
    if (const BookPlay* b = bookNow()) {
      if (!b->skips) v.push_back(Opt::Chapters);
      if ((isEpisodeKey(b->key) || isRssKey(b->key)) && (!episodesUpNext().empty() || rssUpNextWaiting())) v.push_back(Opt::EpisodesNext);
      v.insert(v.end(), {Opt::AddBookmark, Opt::Bookmarks, Opt::Speed, Opt::Sleep});
      if (episodeStreaming(b)) v.push_back(Opt::EpisodeDownload);
      if (musicLent()) v.push_back(Opt::BackToMusic);
      return v;
    }
    v.insert(v.end(), {Opt::UpNext, Opt::Shuffle, Opt::Repeat});
    if (!ratable().empty()) v.push_back(Opt::Rating);
    else if (downloadable()) v.push_back(Opt::Download);
    v.push_back(Opt::Sleep);
    return v;
  }
  // where a streamed song's download is: not asked for, on the card, paused, on its way
  enum class Dl { None, Done, Paused, Going };
  static Dl downloadState(const Item& it) {
    if (!downloadedSong(it.id).empty()) return Dl::Done;
    for (const DownloadJob& j : downloadJobs())
      if (j.id == it.id && j.state == DownloadJob::Paused) return Dl::Paused;
      else if (j.id == it.id && (j.state == DownloadJob::Waiting || j.state == DownloadJob::Running)) return Dl::Going;
    return Dl::None;
  }
  static std::string downloadLabel(const Item& it) {
    switch (downloadState(it)) {
      case Dl::Done: return tr("music.downloaded");
      case Dl::Paused: return tr("music.downloadPaused");
      case Dl::Going: return tr("music.downloading");
      default: return tr("music.download");
    }
  }
  std::string optionLabel(Opt o, const PlayerState& s) const {
    switch (o) {
      case Opt::Scrub: {
        const BookPlay* b = bookNow();
        return !b ? tr("nowPlaying.scrub") : b->skips ? tr("book.np.scrubBook") : tr("book.np.scrubChapter");
      }
      case Opt::UpNext: return tr("nowPlaying.upNext");
      case Opt::Shuffle: return tr("nowPlaying.shuffle", {{"state", s.shuffle ? tr("common.on") : tr("common.off")}});
      case Opt::Repeat:
        return tr("nowPlaying.repeat", {{"mode", s.repeat == 1   ? tr("nowPlaying.repeatAll")
                                                 : s.repeat == 2 ? tr("nowPlaying.repeatOne")
                                                                 : tr("common.off")}});
      case Opt::Download: {
        const Item* it = downloadable();
        return it ? downloadLabel(*it) : tr("music.download");
      }
      case Opt::Rating: {
        const Track* t = g_library.find(ratable());
        int r = t ? t->rating : 0;
        std::string stars;
        for (int k = 0; k < r; k++) stars += "\xe2\xad\x90";  // U+2B50, in color (Roboto has no star)
        return tr("nowPlaying.rating", {{"stars", r ? stars : tr("nowPlaying.ratingNone")}});
      }
      case Opt::Sleep: {
        SleepMode m = sleepMode();
        std::string state = m == SleepMode::Off ? tr("common.off") : m == SleepMode::Minutes ? sleepMark() : sleepEndName();
        return tr("sleep.option", {{"state", state}});
      }
      case Opt::Chapters: return tr("book.chapters");
      case Opt::AddBookmark: return tr("book.addBookmark");
      case Opt::Bookmarks: return tr("book.bookmarks");
      case Opt::Speed: return tr("book.np.speed", {{"speed", speedLabel(bookSpeedNow())}});
      case Opt::BackToMusic: return tr("book.backToMusic");
      case Opt::EpisodesNext: return tr("podcasts.upNext");
      case Opt::EpisodeDownload: {
        const BookPlay* b = bookNow();
        std::string id = !b ? "" : isRssKey(b->key) ? rssIdOf(b->key) : episodeIdOf(b->key);
        for (const DownloadJob& j : downloadJobs())
          if (j.id == id && j.state == DownloadJob::Paused) return tr("music.downloadPaused");
          else if (j.id == id && (j.state == DownloadJob::Waiting || j.state == DownloadJob::Running)) return tr("music.downloading");
        return tr("music.download");
      }
    }
    return "";
  }
  static Icon optionGlyph(Opt o) {
    switch (o) {
      case Opt::Scrub: return Icon::Seek;
      case Opt::UpNext: return Icon::Queue;
      case Opt::Shuffle: return Icon::Shuffle;
      case Opt::Repeat: return Icon::Repeat;
      case Opt::Rating: return Icon::Star;
      case Opt::Download: return Icon::Download;
      case Opt::Sleep: return Icon::Moon;
      case Opt::Chapters: return Icon::Queue;
      case Opt::AddBookmark: return Icon::Plus;
      case Opt::Bookmarks: return Icon::Bookmark;
      case Opt::Speed: return Icon::Gauge;
      case Opt::BackToMusic: return Icon::Note;
      case Opt::EpisodesNext: return Icon::Queue;
      case Opt::EpisodeDownload: return Icon::Download;
    }
    return Icon::Seek;
  }
  void chooseOption() {
    PlayerState s = g_player.state();
    std::vector<Opt> opts = options();
    if (cursor_ < 0 || cursor_ >= int(opts.size())) return;
    const BookPlay* book = bookNow();
    std::string key = book ? book->key : std::string();
    switch (opts[size_t(cursor_)]) {
      case Opt::Scrub:
        options_ = false;
        scrub_.begin();
        break;
      case Opt::UpNext:
        options_ = false;
        g_app->push(makeQueue());
        break;
      case Opt::Shuffle: g_player.setShuffle(!s.shuffle); shuffleShown_ = !s.shuffle; break;
      case Opt::Repeat: g_player.setRepeat(s.repeat == 0 ? 1 : s.repeat == 1 ? 2 : 0); repeatShown_ = s.repeat == 0 ? 1 : s.repeat == 1 ? 2 : 0; break;
      case Opt::Download:  // to the card (Music/YouTube Music), as the song menu's
        if (const Item* it = downloadable()) {
          Item song = *it;
          options_ = false;
          if (downloadState(song) == Dl::None) downloadSong(song);
          else g_app->push(makeMusicDownloads());
        }
        break;
      case Opt::Rating: {
        std::string p = ratable();
        if (const Track* t = g_library.find(p)) g_library.setRating(p, (t->rating + 1) % 6);
        break;
      }
      case Opt::Sleep:
        options_ = false;
        g_app->push(makeSleepTimer());
        break;
      case Opt::Chapters:
        options_ = false;
        g_app->push(makeChapters(key, true));
        break;
      case Opt::AddBookmark:
        options_ = false;
        if (addBookmarkNow()) g_app->toast(tr("book.bookmarkAdded"));
        break;
      case Opt::Bookmarks:
        options_ = false;
        g_app->push(makeBookmarks(key, true));
        break;
      case Opt::Speed:
        options_ = false;
        g_app->push(makeBookSpeed(key));
        break;
      case Opt::BackToMusic:
        options_ = false;
        backToMusic();
        break;
      case Opt::EpisodesNext:
        options_ = false;
        g_app->push(rssUpNextWaiting() ? makeRssUpNext() : makeEpisodesUpNext());
        break;
      case Opt::EpisodeDownload: {  // to the card (Podcasts/<show>): it goes on from there once it's whole
        options_ = false;
        Episode e;
        bool rss = isRssKey(key);
        std::string id = rss ? rssIdOf(key) : episodeIdOf(key);
        bool going = false;
        for (const DownloadJob& j : downloadJobs()) going = going || (j.id == id && j.state != DownloadJob::Done && j.state != DownloadJob::Failed);
        if (going) g_app->push(rss ? makeRssDownloaded() : makePodcastDownloads());
        else if (rss && rssKept(id)) downloadRss(*rssKept(id));
        else if (!rss && episodeDownloadInfo(id, e)) downloadEpisode(e);
        break;
      }
    }
    optionsAt_ = now_ns();
  }
  void drawOptions(Env& e, float w, float h, PlayerState s) {
    // the player takes a moment to publish a change: until it does, show what was chosen
    if (now_ns() - optionsAt_ < 500 * kMs) {
      if (shuffleShown_ >= 0) s.shuffle = shuffleShown_;
      if (repeatShown_ >= 0) s.repeat = repeatShown_;
    } else {
      shuffleShown_ = repeatShown_ = -1;
    }
    std::vector<Opt> opts = options();
    int pw = e.dp(214), rowH = e.dp(28), pad = e.dp(5);
    int n = int(opts.size());
    if (cursor_ >= n) cursor_ = n - 1;  // the song changed to one without a rating
    // as many rows as fit (Large text, an audiobook's seven): the panel scrolls with the cursor
    int fit = std::max(1, (int(h) - 2 * e.dp(8) - 2 * pad) / rowH), shownRows = std::min(n, fit);
    if (cursor_ < optionsTop_) optionsTop_ = cursor_;
    if (cursor_ >= optionsTop_ + shownRows) optionsTop_ = cursor_ - shownRows + 1;
    optionsTop_ = std::max(0, std::min(optionsTop_, n - shownRows));
    int ph = pad + shownRows * rowH + pad;
    float x = float((int(w) - pw) / 2), y = float((int(h) - ph) / 2);
    e.c.layer(7);
    e.c.shape({x, y, float(pw), float(ph)}, e.dpf(10), 0xf21e1e20);
    for (int k = 0; k < shownRows; k++) {
      int i = optionsTop_ + k;
      bool on = i == cursor_;
      Rect r{x + pad, y + pad + float(k * rowH), float(pw - 2 * pad), float(rowH)};
      if (on) e.c.shape(r, e.dpf(6), white);
      int g = e.dp(14), gx = e.dp(10);
      Color ink = on ? e.p.dark : white;
      e.icons.draw(e.c, optionGlyph(opts[size_t(i)]), {r.x + gx, r.y + float((rowH - g) / 2), float(g), float(g)}, ink);
      float tx = r.x + gx + g + e.dp(9);
      Label l = label(e, optionLabel(opts[size_t(i)], s), 13, on, r.x + r.w - e.dp(10) - tx);
      drawLabel(e, l, tx, r.y + float((rowH - l.h) / 2), ink);
    }
    if (shownRows < n) {  // more above or below: a thin bar on the right, where the rows are
      float trackH = float(shownRows * rowH), barH = trackH * float(shownRows) / float(n);
      float by = y + pad + trackH * float(optionsTop_) / float(n);
      e.c.shape({x + pw - e.dpf(3.5f), by, e.dpf(2), barH}, e.dpf(1), whiteA(110));
    }
  }
  Scrubber scrub_;
  LyricsView lyrics_;
  Requests requests_;
  std::string lyricsFor_;
  bool loadPending_ = false;
  bool artMissing_ = false;  // a streamed song's artwork didn't come: drawn again every 3 s
  int64_t artTried_ = 0;
  int64_t now_ = 0;
  bool options_ = false;
  int cursor_ = 0, optionsTop_ = 0;
  int shuffleShown_ = -1, repeatShown_ = -1;
  int64_t optionsAt_ = 0;
  Shown shown_;
  // the song change under way: the song before, which way (1: the next, from the right), since when
  void noticeChange(const std::string& path, const PlayerState& s) {
    if (path == lastPath_) return;
    // an audiobook's next file is its next chapter: the book stays (its name fades in instead)
    const BookPlay* b = bookNow();
    bool sameBook = b && std::find(b->paths.begin(), b->paths.end(), lastPath_) != b->paths.end() &&
                    std::find(b->paths.begin(), b->paths.end(), path) != b->paths.end();
    if (!lastPath_.empty() && !path.empty() && !sameBook) {
      fromPath_ = lastPath_;
      int64_t now = now_ns();
      if (hintAt_ && now - hintAt_ < 3000 * kMs) changeDir_ = hintDir_;
      else changeDir_ = s.pos < lastPos_ && !(s.pos == 0 && lastPos_ == s.count - 1) ? -1 : 1;
      changeAt_ = now;
    }
    hintAt_ = 0;
    lastPath_ = path, lastPos_ = s.pos;
  }
  float changeT(int64_t now) const {
    if (!changeAt_) return 1;
    return std::min(1.f, float(now - changeAt_) / 320e6f);
  }
  bool changing(int64_t now) const { return changeAt_ && now - changeAt_ < 340 * kMs; }
  // The songs before and after this one have their covers (and backdrops) loaded while it plays, so
  // Next or Previous slides in a cover that is already there. Asked for only at the change, the cover
  // came about 100 ms into the 320 ms slide, two thirds of its way: an empty frame slid in, and the
  // cover faded in at the end, which looked like a lag.
  void warmNeighbors(Env& e, const PlayerState& s, int art, float cw) {
    if (s.index < 0) return;
    // which songs they are: worked out again when the song, the order or the modes change
    uint64_t key = uint64_t(uint32_t(s.index)) << 32 ^ uint64_t(uint32_t(s.count)) << 4 ^ uint64_t(s.shuffle ? 8 : 0) ^ uint64_t(s.repeat & 7);
    if (key != neighborsKey_) {
      neighborsKey_ = key;
      neighbors_[0].clear(), neighbors_[1].clear();
      // where Next and Previous go (engine.cpp kNext, kPrevious), not the song up next: with Repeat One
      // that is this one again
      const std::vector<std::string>& q = g_player.queue();
      PlayerState full = g_player.state(true);
      int n = std::min(full.count, kMaxQueue);
      int after = full.pos + 1 < n ? full.pos + 1 : full.repeat == 1 && n > 0 ? 0 : -1, before = full.pos - 1;
      for (int k = 0; k < 2; k++) {
        int at = k ? after : before;
        if (at < 0 || at >= n) continue;
        int i = full.order[at];
        if (i >= 0 && i < int(q.size())) neighbors_[k] = q[size_t(i)];
      }
    }
    // their words shaped too, once (wrapping a title shapes it many times: about 17 ms on the Y1, which
    // the slide's first frame paid, a refresh missed), in a still moment: a while after the last slide,
    // in one of the progress bar's frames, where a long frame shows nothing
    if (shapedKey_ != neighborsKey_ && (!changeAt_ || e.now - changeAt_ > 900 * kMs)) {
      shapedKey_ = neighborsKey_;
      for (const std::string& p : neighbors_) {
        if (p.empty()) continue;
        SongInfo song = songInfo(p);
        auto parts = firstAndRest(song.subtitle);
        wrap(e, song.title, 20, true, cw, 2);
        label(e, parts.first, 13, false, cw);
        label(e, parts.second, 11, false, cw);
      }
    }
    for (const std::string& p : neighbors_) {
      if (p.empty()) continue;
      std::string a = artOf(p, 400);
      if (a.empty()) continue;
      float alpha = 0;
      e.covers.get(a, art, art, 0, e.now, &alpha, 3 * 1000 * kMs);
      e.covers.get(a, 6, 6, -art, e.now, &alpha, 3 * 1000 * kMs);
    }
  }
  uint64_t neighborsKey_ = ~0ull, shapedKey_ = ~0ull;
  std::string neighbors_[2];
  std::string lastPath_, fromPath_;
  int lastPos_ = -1, changeDir_ = 1, hintDir_ = 1;
  int64_t changeAt_ = 0, hintAt_ = 0;
};

}  // namespace

std::unique_ptr<Screen> makeNowPlayingPreview() { return std::make_unique<NowPlayingScreen>(); }

void openNowPlaying(bool forcePlayback) {
  // the radio is what's playing
  PlayerState s = g_player.state();
  if (s.fmOn && !s.playing) return g_app->push(makeFm());
  if (!g_player.active()) return;
  int64_t t0 = now_ns();
  auto np = std::make_unique<NowPlayingScreen>(forcePlayback);
  if (g_traceSlow && now_ns() - t0 > 2 * kMs) slowTrace("slow: Now Playing took %.1f ms to make\n", (now_ns() - t0) / 1e6);
  g_app->push(std::move(np));
}

}  // namespace rondo::shell
