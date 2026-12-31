#pragma once

#include <memory>
#include <string>

#include "declarative.h"

namespace rondo::shell {

class DeclarativeScreen : public Screen {
 public:
  DeclarativeScreen(std::string title, std::string sceneId);

  std::string title() const override { return title_; }
  bool statusBar() const override { return false; }
  void onShow() override;
  bool onAction(Action action, int steps) override;
  bool tick(int64_t now) override;
  bool step(float) override;
  int64_t wakeAt() const override;
  void draw(Env& e, float w, float h) override;

 protected:
  virtual const SceneBindings* sceneBindings() const { return nullptr; }
  virtual bool sceneAction(const std::string&) { return false; }
  DeclarativeScene& scene() { return scene_; }
  const DeclarativeScene& scene() const { return scene_; }

 private:
  std::string title_;
  DeclarativeScene scene_;
  bool dirty_ = true;
};

std::unique_ptr<Screen> makeScenePreview();
std::unique_ptr<Screen> makeLayoutPreview();
std::unique_ptr<Screen> makePlayerPreview();

}  // namespace rondo::shell
