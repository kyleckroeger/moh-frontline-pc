#ifndef PC_DOLPHIN_AX_H
#define PC_DOLPHIN_AX_H

/* AX, the DSP voice mixer, for the PC port. Aurora has no AX header. This uses
 * the decomp's copy of the 2001 SDK header, the release the game's verified
 * code is built against, so its voice parameter block (AXPB) and sync flags are
 * the ones the game writes. Included through this file, it picks up Aurora's
 * types (u32 is uint32_t) and 64-bit pointers; the GameCube offsets in its
 * comments don't hold on PC, and game code no longer depends on them (decomp
 * research/notes/sdk-views.md). The DSP image and task externs it declares
 * (axDspSlave, task, ax_dram_image) have no PC definition: the port mixes on the
 * CPU instead (pc/sdk/ax, following public format docs and the SDK's CPU-side
 * AX code). Source: doldecomp/dolsdk2001, via the decomp's include/dolsdk2001
 * (see its docs/Licensing.md). */

#include "../../../../extern/decomp/include/dolsdk2001/dolphin/ax.h"

#endif
