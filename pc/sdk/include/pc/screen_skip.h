#ifndef PC_SCREEN_SKIP_H
#define PC_SCREEN_SKIP_H

/* PC-only: front-end screens a keyboard and mouse player goes straight past
 * (pc/main/screen_skip.cpp). The screen is still loaded and run as on the
 * GameCube; the port only presses its keys for the player, so the screen's
 * own script makes the choice, sends its messages and moves on. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* UISInternalActivateScreen: a studio made screen `id` of `group` current,
 * after its activation handlers ran. */
void pcScreenActivated(u32 group, u32 id);

/* UISInternalLoadScreen: a studio loaded screen `id` of `group`, before it
 * draws anything (its transition in runs before it becomes current). */
void pcScreenLoaded(u32 group, u32 id);

/* IStudio::iSirenEventProcessFnc, before a studio's pad events each update:
 * its current screen (0xffff for none), the screen's first control (its
 * script's variables follow it: the name entry screens keep the selected
 * key there) and how many modal screens are open over it. */
void pcStudioScreen(const void* studio, u32 group, u32 id, const void* control, u32 modals);

#ifdef __cplusplus
}
#endif

#endif
