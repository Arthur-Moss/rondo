#include "declarative_screen.h"

#include <algorithm>
#include <utility>

#include "../core/lang.h"

namespace rondo::shell {

DeclarativeScreen::DeclarativeScreen(std::string title, std::string sceneId)
    : title_(std::move(title)), scene_(std::move(sceneId)) {}

void DeclarativeScreen::onShow() {
  dirty_ = true;
  scene_.refresh(g_dashboardAssets, now_ns(), true);
}
bool DeclarativeScreen::onAction(Action action, int steps) {
  bool handled = scene_.handleAction(action, steps, [this](const std::string& name) { return sceneAction(name); });
  dirty_ |= handled;
  return handled;
}
bool DeclarativeScreen::tick(int64_t now) {
  bool changed = scene_.refresh(g_dashboardAssets, now);
  return std::exchange(dirty_, false) || changed;
}

void DeclarativeScreen::draw(Env& e, float w, float h) {
  if (scene_.valid()) {
    SceneContext context{e};
    context.width = w, context.height = h;
    context.bindings = sceneBindings();
    scene_.draw(context);
    return;
  }
  e.c.fill({0, 0, w, h}, rgb(0x252a33));
  Label message = label(e, tr("scene.unavailable"), 14, true, w - e.dp(32));
  drawLabel(e, message, e.dp(16), e.dp(16), rgb(0xf5f2ea));
}

namespace {

class PreviewBindings final : public SceneBindings {
 public:
  PreviewBindings(const DeclarativeScene& scene, const bool& active) : scene_(scene), active_(active) {}

  std::string text(const std::string& name) const override {
    if (name == "title") return tr("settings.theme.scenePreview");
    if (name == "version") return std::string("Rondo ") + kVersion;
    if (name == "source") return scene_.source();
    if (name == "hint") return tr("settings.theme.scenePreviewHint");
    if (name == "button") return tr("settings.theme.scenePreviewToggle");
    if (name == "icon") return "Info";
    return "";
  }
  bool flag(const std::string& name) const override {
    if (name == "external") return scene_.source().rfind("/storage/", 0) == 0;
    if (name == "previewActive") return active_;
    return false;
  }
  float number(const std::string& name) const override {
    if (name == "textScale") return g_config.theme.textScale;
    if (name == "previewProgress") return active_ ? 1.f : 0.f;
    return 0;
  }

 private:
  const DeclarativeScene& scene_;
  const bool& active_;
};

class ScenePreviewScreen final : public DeclarativeScreen {
 public:
  ScenePreviewScreen()
      : DeclarativeScreen(tr("settings.theme.scenePreview"), "scene_preview"), bindings_(scene(), active_) {}

 protected:
  const SceneBindings* sceneBindings() const override { return &bindings_; }
  bool sceneAction(const std::string& name) override {
    if (name != "togglePreview") return false;
    active_ = !active_;
    return true;
  }

 private:
  bool active_ = false;
  PreviewBindings bindings_;
};

class LayoutBindings final : public SceneBindings {
 public:
  explicit LayoutBindings(const bool& active) : active_(active) {}

  std::string text(const std::string& name) const override {
    if (name == "title") return tr("settings.theme.layoutPreview");
    if (name == "button") return tr("settings.theme.layoutPreviewToggle");
    if (name == "hint") return tr("settings.theme.layoutPreviewHint");
    return "";
  }
  bool flag(const std::string& name) const override { return name == "layoutActive" && active_; }
  float number(const std::string& name) const override { return flag(name) ? 1.f : 0.f; }

 private:
  const bool& active_;
};

class LayoutPreviewScreen final : public DeclarativeScreen {
 public:
  LayoutPreviewScreen()
      : DeclarativeScreen(tr("settings.theme.layoutPreview"), "layout_preview"), bindings_(active_) {}

 protected:
  const SceneBindings* sceneBindings() const override { return &bindings_; }
  bool sceneAction(const std::string& name) override {
    if (name != "toggleLayout") return false;
    active_ = !active_;
    return true;
  }

 private:
  bool active_ = false;
  LayoutBindings bindings_;
};

class PlayerPreviewScreen final : public DeclarativeScreen {
 public:
  PlayerPreviewScreen() : DeclarativeScreen(tr("nowPlaying.header"), "player_preview") {}

  bool tick(int64_t now) override {
    bool changed = DeclarativeScreen::tick(now);
    PlayerState s = g_player.state();
    std::string path = s.index >= 0 ? std::string(s.path) : std::string();
    if (path != path_) {
      fromPath_ = path_;
      if (lastIndex_ >= 0 && s.index >= 0) changeDir_ = s.index >= lastIndex_ ? 1 : -1;
      lastIndex_ = s.index;
      path_ = path;
      changeAt_ = now;
      changed = true;
    }
    return changed || s.playing;
  }
  bool step(float) override { return now_ns() - changeAt_ < 320 * kMs; }
  int64_t wakeAt() const override { return now_ns() - changeAt_ < 320 * kMs ? now_ns() : 0; }
  void draw(Env& e, float w, float h) override {
    PlayerState s = g_player.state();
    PlaybackSceneContext context{e};
    context.width = w, context.height = h;
    context.state = &s;
    context.path = path_;
    context.fromPath = fromPath_;
    context.shownPos = PlayerHost::positionAt(s, e.now);
    context.changeT = std::clamp(float(e.now - changeAt_) / float(320 * kMs), 0.f, 1.f);
    context.changeDir = changeDir_;
    context.artMissing = &artMissing_;
    scene().draw(context);
  }

 protected:
  bool sceneAction(const std::string& name) override {
    if (name == "togglePlayback") transportToggle();
    else if (name == "nextTrack") transportNext();
    else if (name == "prevTrack") transportPrev();
    else if (name == "openQueue") g_app->push(makeQueue());
    else if (name == "openClassic") openNowPlaying();
    else if (name == "toggleShuffle") g_player.setShuffle(!g_player.state().shuffle);
    else if (name == "cycleRepeat") {
      PlayerState s = g_player.state();
      g_player.setRepeat(s.repeat == 0 ? 1 : s.repeat == 1 ? 2 : 0);
    } else return false;
    return true;
  }

 private:
  std::string path_, fromPath_;
  int lastIndex_ = -1;
  int64_t changeAt_ = now_ns() - 320 * kMs;
  int changeDir_ = 1;
  bool artMissing_ = false;
};

}  // namespace

std::unique_ptr<Screen> makeScenePreview() { return std::make_unique<ScenePreviewScreen>(); }
std::unique_ptr<Screen> makeLayoutPreview() { return std::make_unique<LayoutPreviewScreen>(); }
std::unique_ptr<Screen> makePlayerPreview() { return std::make_unique<PlayerPreviewScreen>(); }

}  // namespace rondo::shell
