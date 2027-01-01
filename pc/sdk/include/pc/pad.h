#ifndef PC_PAD_H
#define PC_PAD_H

/* PC-only: what of the PC's controller the game gets as a GameCube's. */

#ifdef __cplusplus
extern "C" {
#endif

struct PADStatus;

/* Called after every clamped read of the controllers (ipad.cpp's sampling and
 * the port's own between updates): takes the first controller's buttons and
 * sticks out of it where they aren't the game's to read as a GameCube pad: in
 * the Modern controller layout, whose buttons arrive through pcInputKeys, and
 * while the settings or the port's own questions are open (then until each
 * button is let go). Changes nothing with no PC controller. (pad_play.cpp) */
void pcFilterPads(struct PADStatus* pads);

/* Whether the first controller should shake: not while the keyboard and mouse
 * are in use. 1 for every other port. */
int pcPadRumble(int port);

/* Called as a layout is chosen in the Options' Controller screen: with a controller that plays in the PC's Modern
 * layout, the game's layouts replace it, so the one chosen is the one that plays. */
void pcControllerLayoutPicked(void);

#ifdef __cplusplus
}
#endif

#endif
