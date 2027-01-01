#ifndef PC_PAUSE_SETTINGS_H
#define PC_PAUSE_SETTINGS_H

/* PC-only: F1 SETTINGS on the pause screen (pc/main/pause_settings.cpp).
 *
 * The pause screen's bottom row names what the buttons do: CHANGE and CHOOSE.
 * The port adds the menus' F1 SETTINGS (pc/main/settings_legend.cpp) as the
 * third, and moves the game's two left so the row stays centred. Off in
 * scripted runs, so nothing changes there. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* TibTextDraw and TibPolyDraw: how far to move what is drawn at height `y`
 * sideways, in the game's 640x448: the pause screen's row, else 0. */
f32 pcPauseLegendShift(f32 y);

/* CInputManager::Update: a menu sound (message 530's number) for something of
 * the port's in the menus (F1 SETTINGS clicked, the quit question), played as
 * the screens play their own (GameMessage), or -1. */
int pcPauseSettingsSound(void);

#ifdef __cplusplus
}
#endif

#endif
