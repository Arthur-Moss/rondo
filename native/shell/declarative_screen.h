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
  bool tick(int64_t now) override;
  void draw(Env& e, float w, float h) override;

 protected:
  virtual const SceneBindings* sceneBindings() const { return nullptr; }
  const DeclarativeScene& scene() const { return scene_; }

 private:
  std::string title_;
  DeclarativeScene scene_;
};

std::unique_ptr<Screen> makeScenePreview();

}  // namespace rondo::shell
