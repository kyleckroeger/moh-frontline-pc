#include "game_layer.hpp"

#include <aurora/imgui.h>
#include <imgui_internal.h>

#include <memory>

namespace pc {
namespace {

// The list needs no Dear ImGui context (none runs headless): its own shared data, with a 1x1 white texture's
// middle as the white pixel filled shapes use.
ImDrawListSharedData g_shared;
std::unique_ptr<ImDrawList> g_list;
ImTextureID g_white{};
bool g_begun = false;

}  // namespace

ImDrawList& gameLayer() {
  if (!g_list) {
    g_shared.TexUvWhitePixel = ImVec2(0.5f, 0.5f);
    g_shared.InitialFlags = ImDrawListFlags_None;
    g_list = std::make_unique<ImDrawList>(&g_shared);
    const unsigned char white[4] = {255, 255, 255, 255};
    g_white = aurora_imgui_add_texture(1, 1, white);
  }
  if (!g_begun) {
    g_list->_ResetForNewFrame();
    g_list->PushClipRect(kLayerAllMin, kLayerAllMax);
    g_list->PushTextureID(g_white);
    g_begun = true;
  }
  return *g_list;
}

void submitGameLayer() {
  aurora_imgui_set_game_layer(g_begun ? g_list.get() : nullptr, kLayerWidth, kLayerHeight);
  g_begun = false;
}

}  // namespace pc
