#ifndef PC_PROMPTS_H
#define PC_PROMPTS_H

/* PC-only: button prompts that follow the input device (pc/main/prompts.cpp).
 *
 * The menus and hints name GameCube buttons: sprites of the A, B, X and Y
 * buttons and the control pad in the menus' legends and on the pause screen,
 * and text ("Press ACTION to Open Door", "press the A Button to continue").
 * While the player uses the keyboard and mouse, they are drawn as the keys
 * bound to those actions instead. Only drawing changes: the game draws and
 * queues exactly what it always does, and the port swaps a sprite's texture
 * and a text run's characters as they go to the GPU, so game memory is the
 * same whichever prompts show. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CSprite's constructor and destructor: which sprites are prompts. */
void pcPromptSprite(const void* sprite, const char* name);
void pcPromptSpriteGone(const void* sprite);
/* CSprite's constructor, once the sprite's file is loaded: pictures that have
 * buttons painted in them (the journal's pages, the controller layouts) are
 * remade from it, with keys in place of the buttons (pc/main/page_prompts.hpp). */
void pcPromptSpriteFile(const void* sprite, const void* file, int size);

/* CSprite::Link, after the sprite's own texture is loaded on GX_TEXMAP0: loads
 * the keyboard or mouse picture there instead, if the sprite is a prompt. */
void pcPromptSpriteLoad(const void* sprite);

/* Where the next texts drawn are anchored, for a replacement of another width:
 * 0 at their left (the default), 0.5 their centre, 1 their right. */
void pcPromptSetAlign(float align);
float pcPromptAlign(void);

/* CFont::DrawText: the text to show instead of `text`, or null. */
const char* pcPromptText(const char* text);

/* The messages during play: whether this one isn't to be drawn, as it names a button and the player turned such hints
 * off. The game still has the message, and takes it down in its own time. */
int pcPromptHidden(const char* text);

/* CFont::DrawText, after the game queued `run` (`size` bytes, the run as
 * CFont::Render copies it) and the port laid out the replacement text as
 * `alt`: CFont::Link shows `alt` wherever it finds those bytes. */
void pcPromptRun(const void* run, unsigned size, const void* alt, unsigned altSize);

/* CFont::Link: the run to draw instead of `run`, or null. */
const void* pcPromptRunFor(const void* run, unsigned size);

#ifdef __cplusplus
}
#endif

#endif
