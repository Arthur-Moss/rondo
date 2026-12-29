// A small, versioned component scene for native shell screens. The scene owns presentation only:
// playback, input and player state stay with the screen. See assets/themes/now_playing.json.
#pragma once
#include <stdint.h>

#include <memory>
#include <string>

#include "screens.h"

namespace rondo::shell {

struct PlaybackSceneContext {
  Env& e;
  float width = 0, height = 0;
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
  float scrubMarker = -1;
  bool* artMissing = nullptr;
};

// The external scene, when present, is re-read after a card edit. A malformed or unsupported scene
// falls back to the bundled one; the last valid scene remains usable if both reads fail.
class DeclarativeScene {
 public:
  DeclarativeScene();
  ~DeclarativeScene();
  DeclarativeScene(const DeclarativeScene&) = delete;
  DeclarativeScene& operator=(const DeclarativeScene&) = delete;

  bool refresh(const std::string& assetsDir, int64_t now, bool force = false);
  bool valid() const;
  std::string source() const;
  void draw(PlaybackSceneContext& context);

  struct Impl;
 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace rondo::shell
