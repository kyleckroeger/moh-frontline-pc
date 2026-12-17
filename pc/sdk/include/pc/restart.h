#ifndef PC_RESTART_H
#define PC_RESTART_H

/* The module hand-off that LoadElf uses (pc/main/restart.cpp). */

#ifdef __cplusplus
extern "C" {
#endif

/* The size of what the GameCube keeps at 0x80003100 (LoadElf.h), rounded up. */
#define PC_RESTART_BLOCK_SIZE 0x4000

void* pcRestartBlock(void);

/* Starts the process again with the block's contents kept. Doesn't return. */
#ifdef __cplusplus
[[noreturn]]
#endif
void pcRestartGame(void);

#ifdef __cplusplus
}
#endif

#endif
