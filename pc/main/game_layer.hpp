// The port's pieces drawn as part of the game's own picture: the F1 SETTINGS legend (settings_legend.hpp), the main
// menu's quit question (quit_game.hpp) and "Loading..." (loading_text.hpp). They are drawn into the game's frame at
// its resolution, before Aurora scales it to the window and applies the deflicker filter, sharpening, brightness
// and the look (aurora_imgui_set_game_layer), so they look as the game's own drawing does at any render resolution
// and preset. The settings overlay and the frame counter stay Dear ImGui's, sharp at the window's resolution.
//
// Nothing the game draws, reads back or copies changes: the frame dumps (--dump-frames) are the game's frame without
// them. --dump-presented's pictures, the frame as presented, show them (the frame before's: the layer is taken as
// a frame ends).
#pragma once

#include <imgui.h>

namespace pc {

// The layer's coordinates: the game's 640x448, fitted into its picture as the menus are (the largest centred
// rectangle of that shape). A piece covering the whole picture (a dimmed or black screen) uses kLayerAll.
constexpr float kLayerWidth = 640.0f, kLayerHeight = 448.0f;
constexpr ImVec2 kLayerAllMin{-8192.0f, -8192.0f}, kLayerAllMax{8192.0f, 8192.0f};

// This frame's list (empty at the frame's first use). Its default texture is plain white, for filled rectangles;
// it draws without anti-aliasing, as the game does. Game thread.
ImDrawList& gameLayer();

// Just before aurora_end_frame: hands the frame's list to Aurora (nothing if none was drawn); the next frame's
// starts empty.
void submitGameLayer();

}  // namespace pc
