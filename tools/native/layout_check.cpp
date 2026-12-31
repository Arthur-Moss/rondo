#include "scene_check.h"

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
