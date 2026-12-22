#ifndef PC_PAUSE_SETTINGS_H
#define PC_PAUSE_SETTINGS_H

/* PC-only: a SETTINGS item on the pause screen, between CONTINUE and QUIT, that
 * opens the settings overlay (pc/main/pause_settings.cpp).
 *
 * The pause screen's script knows two items; the third is the port's. It is
 * drawn by TibTextDraw with the font CONTINUE is drawn with, in the colours the
 * game gives CONTINUE and QUIT (lit or not), in a thin white box that marks it
 * as an addition. Its selection lives on the PC side: the menu keys it takes
 * (left, right, A) are taken out of the key table after the input update, so
 * the screen's own selection stays on CONTINUE or QUIT. Off in scripted runs,
 * so nothing changes there. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* TibTextDraw, before it colours the font: `settled` is the text's colour once
 * its animations end (the pause screen lights its item 127 and leaves the
 * other 64); `color` is the font's colour, which the call may change (the
 * game's lit item looks unlit while SETTINGS is selected). */
void pcPauseTextColor(const char* text, const f32 settled[4], u8 color[4]);

/* TibTextDraw, after drawing a text at `rect` (x0, y0, x1, y1 in the game's
 * 640x448): whether to draw SETTINGS now, `width` by `height` in this font,
 * and where (x, y: as DrawText takes them), in which colour, and its box. */
typedef struct PCPauseItem {
    f32 x, y;
    u8 color[4];
    f32 box[4];   /* x0, y0, x1, y1 */
    f32 line;     /* the box's line width */
} PCPauseItem;
BOOL pcPauseSettingsItem(const char* text, const f32 rect[4], f32 width, f32 height, PCPauseItem* item);

/* CFont: the run of text just queued gets a box (x0, y0, x1, y1, as the run's
 * coordinates, and a line width), drawn after the run where the run is drawn;
 * pcFontBoxFor gives it back by the run's bytes (out: the box, then the line
 * width) as CFont::Link draws the runs. */
void pcFontBoxRun(const void* run, unsigned size, const f32 box[4], f32 line);
BOOL pcFontBoxFor(const void* run, unsigned size, f32 out[5]);

/* CInputManager::Update, after the keyboard is added for the first player: the
 * menu keys' values this update (left, right, A: 1 on a press). Those SETTINGS
 * takes are set to 0. */
void pcPauseSettingsKeys(int* left, int* right, int* accept);
/* After pcPauseSettingsKeys: the pause screen's sound (its message 530's number) for a press the item took, played
 * as the screen plays its own (GameMessage), or -1: the move sound onto or off SETTINGS, the choose sound on it. */
int pcPauseSettingsSound(void);

#ifdef __cplusplus
}
#endif

#endif
