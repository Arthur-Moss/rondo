// A small, versioned component scene for native shell screens. The scene owns presentation only:
// input and screen state stay with the host. See assets/themes/now_playing.json.
#pragma once
#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "screens.h"

namespace rondo::shell {

class SceneBindings {
 public:
  virtual ~SceneBindings() = default;
  virtual std::string text(const std::string&) const { return ""; }
  virtual bool flag(const std::string&) const { return false; }
  virtual float number(const std::string&) const { return 0; }
  virtual int listSize(const std::string&) const { return 0; }
  virtual std::string listText(const std::string&, int, const std::string&) const { return ""; }
};

struct SceneTheme {
  std::string id, name;
};
std::vector<SceneTheme> availableSceneThemes();

struct SceneContext {
  Env& e;
  float width = 0, height = 0;
  const SceneBindings* bindings = nullptr;
};

struct PlaybackSceneContext;
class PlaybackSceneBindings final : public SceneBindings {
 public:
  explicit PlaybackSceneBindings(const PlaybackSceneContext& context) : context_(context) {}

  std::string text(const std::string& name) const override;
  bool flag(const std::string& name) const override;
  float number(const std::string& name) const override;
  int listSize(const std::string& name) const override;
  std::string listText(const std::string& name, int index, const std::string& field) const override;

 private:
  const PlaybackSceneContext& context_;
};

struct PlaybackSceneContext : SceneContext {
  explicit PlaybackSceneContext(Env& env) : SceneContext{env}, playbackBindings(*this) { bindings = &playbackBindings; }
  PlaybackSceneContext(const PlaybackSceneContext&) = delete;
  PlaybackSceneContext& operator=(const PlaybackSceneContext&) = delete;
  PlaybackSceneContext(PlaybackSceneContext&&) = delete;
  PlaybackSceneContext& operator=(PlaybackSceneContext&&) = delete;

  PlaybackSceneBindings playbackBindings;
  const PlayerState* state = nullptr;
  std::string path, fromPath;
  const BookPlay* book = nullptr;
  int chapter = -1;
  int64_t chapterLo = 0, chapterHi = 0;
  int speed = 100;
  int64_t shownPos = 0;
  float changeT = 1, chapterT = 1;
  int changeDir = 1, chapterDir = 1;
  bool scrubbing = false;
  bool menuOpen = false;
  float scrubMarker = -1;
  bool* artMissing = nullptr;
  bool previous = false;
};

// The external <id>.json scene, when present, is re-read after a card edit. A malformed or
// unsupported scene falls back to the bundled one; the last valid scene remains usable if both reads fail.
class DeclarativeScene {
 public:
  explicit DeclarativeScene(std::string id);
  ~DeclarativeScene();
  DeclarativeScene(const DeclarativeScene&) = delete;
  DeclarativeScene& operator=(const DeclarativeScene&) = delete;

  bool refresh(const std::string& assetsDir, int64_t now, bool force = false);
  bool valid() const;
  bool hasMenu() const;
  bool animating(int64_t now) const;
  std::string source() const;
  void draw(SceneContext& context);
  void draw(PlaybackSceneContext& context);
  bool handleAction(Action action, int steps, const std::function<bool(const std::string&)>& handler);
  bool handleAction(Action action, int steps, const std::function<bool(const std::string&, int)>& handler);

  struct Impl;
 private:
  void draw(SceneContext& context, PlaybackSceneContext* playback);

  std::unique_ptr<Impl> impl_;
};

}  // namespace rondo::shell
