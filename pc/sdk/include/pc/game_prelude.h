#ifndef PC_GAME_PRELUDE_H
#define PC_GAME_PRELUDE_H

/* Force-included into every game source file on PC (never into the PC SDK or
 * Aurora). It sends a few SDK calls to PC SDK wrappers in front of Aurora's
 * versions, so the decomp's source stays as it is, and includes only the host's
 * math.h, pc/msl_math.h, and pc/game_types.h and pc/script_ptr.h, which include
 * nothing else.
 *
 * DVD: on the GameCube a read's completion is an interrupt that marks the
 * command done and calls its callback in one step. Aurora completes reads on
 * its worker thread and calls the callback there, alongside game code. The
 * wrappers deliver the callback as a disc interrupt (pc/sdk/dvd/dvd.cpp) and
 * report the command busy until then. */

#define DVDReadAsyncPrio pcDVDReadAsyncPrio
#define DVDGetCommandBlockStatus pcDVDGetCommandBlockStatus
#define DVDGetFileInfoStatus pcDVDGetFileInfoStatus
#define DVDGetDriveStatus pcDVDGetDriveStatus
#define DVDCancel pcDVDCancel

/* CARD: the game calls CARDInit() with no arguments; Aurora's PC version takes
 * the game and maker codes. pcCARDInit (pc/sdk/card) reads them from the disc
 * header. The macro also turns Aurora's declaration in <dolphin/card.h> into a
 * matching declaration of pcCARDInit. */
#ifdef __cplusplus
extern "C" void pcCARDInit(void);
#endif
#define CARDInit(...) pcCARDInit()
/* The calls that change the card, so pcCARDBusy knows (pc/card.h). As with
 * the DVD names, Aurora's declarations become the wrappers'. */
#define CARDCreateAsync pcCARDCreateAsync
#define CARDDelete pcCARDDelete
#define CARDFormatAsync pcCARDFormatAsync
#define CARDSetAttributes pcCARDSetAttributes
#define CARDSetStatus pcCARDSetStatus
#define CARDWrite pcCARDWrite
#define CARDWriteAsync pcCARDWriteAsync

/* ARQ: requests filled in, and completed by an interrupt (pc/sdk/ar/ar.cpp). */
#define ARQPostRequest pcARQPostRequest

/* GX: the platform captures frames just before the display copy (pc/gx.h). */
#define GXCopyDisp pcGXCopyDisp
/* Aurora's render mode record has no tag, so C++ names the type GXRenderModeObj.
 * Files that declare it by the original SDK's tag must mean the same type. */
#define _GXRenderModeObj GXRenderModeObj

#ifdef __cplusplus
/* Code that writes GX commands to the pipe's address (0xCC008000) itself uses
 * pcWGPipe in its place: pcWGPipe.f32 = x is one write, to the FIFO or to
 * where GXRedirectWriteGatherPipe points. */
extern "C" void pcGXPipeWrite(unsigned int value, unsigned int size);
struct PCWGPipe {
  struct U8 {
    void operator=(unsigned char v) const { pcGXPipeWrite(v, 1); }
  } u8, s8;
  struct U16 {
    void operator=(unsigned short v) const { pcGXPipeWrite(v, 2); }
  } u16, s16;
  struct U32 {
    void operator=(unsigned int v) const { pcGXPipeWrite(v, 4); }
  } u32, s32;
  struct F32 {
    void operator=(float v) const { pcGXPipeWrite(__builtin_bit_cast(unsigned int, v), 4); }
  } f32;
};
static const PCWGPipe pcWGPipe = {};
#endif

/* The bus and CPU clocks, which the GameCube's boot code leaves at 0x800000F8
 * and 0x800000FC. The timer runs at a quarter of the bus clock, as Aurora's
 * OS_TIMER_CLOCK does. */
#ifdef __cplusplus
static constexpr unsigned int pcBusClock() { return 162000000u; }
static constexpr unsigned int pcCoreClock() { return 486000000u; }
#endif

/* The C library's maths is MSL's, as on the GameCube: the host's sin, pow and so on
 * round differently in the last bit, which movement and collision amplify. Game code
 * calls MSL's double versions (pc/msl_math.h) under the standard names. The host's
 * math.h comes first, so that its float overloads (sin(float) and the like) keep their
 * own names: MWCC's C library has none, and a float argument goes to the double
 * version. sqrtf is MSL's inline one (the decomp's include/game/msl_sqrtf.h, which
 * these names make pcSqrtf), three Newton steps from __frsqrte. */
#include <math.h>
#include <pc/msl_math.h>
#define sin pcMslSin
#define cos pcMslCos
#define tan pcMslTan
#define atan pcMslAtan
#define atan2 pcMslAtan2
#define acos pcMslAcos
#define asin pcMslAsin
#define pow pcMslPow
#define fmod pcMslFmod
#define floor pcMslFloor
#define sqrt pcMslSqrt
#define sqrtf pcSqrtf

/* The C library's rand and srand: the game's calls go to pc/parity.h's, which give the
 * numbers the GameCube's C library (MSL) gives when --seed or --input-script asks for them,
 * and the host's otherwise. */
#ifdef __cplusplus
extern "C" {
#endif
int rand(void) __asm__("pcGameRand");
void srand(unsigned int) __asm__("pcGameSRand");
#ifdef __cplusplus
}
#endif

/* Addresses passed as integers (the decomp's include/game/GameAddr.h, e.g.
 * ARQPostRequest's source and destination) are `unsigned long` on the
 * GameCube, too small for a pointer here. This is uintptr_t, which Aurora takes. */
#define GAME_ADDR_TYPE __UINTPTR_TYPE__

/* The game replaces the global operator new and delete with its own heap. In one
 * executable that would also give its heap to Aurora, the graphics driver and the
 * C++ library, on any thread. These names keep the game's versions to game code. */
#ifdef __cplusplus
void* operator new(__SIZE_TYPE__) __asm__("pcGameNew");
void* operator new[](__SIZE_TYPE__) __asm__("pcGameNewArray");
void operator delete(void*) noexcept __asm__("pcGameDelete");
void operator delete[](void*) noexcept __asm__("pcGameDeleteArray");
#endif

/* The game's globals go in sections of their own, .gdata and .gbss, where only game code adds to them: a global's
 * place there changes only when game code does (pc::stableAddr32), and a fingerprint of game state can cover them
 * without the port's (pc/main/fingerprint.cpp). Constants and string literals stay in .rdata. Test code built
 * like the game's (the parity trace) defines PC_NOT_GAME_STATE to keep its globals out. */
#ifndef PC_NOT_GAME_STATE
#pragma clang section data=".gdata" bss=".gbss"
#endif
/* A static the port adds to game code (a PC patch's counter, say) is the port's, not the game's: PC_HOST_STATIC keeps
 * it out of .gdata and .gbss, so adding one never moves the game's globals. They have a section of their own,
 * .pchost, which the in-place restart puts back as the program found it, with the game's (pc/main/inplace_restart.cpp). */
#define PC_HOST_STATIC static __attribute__((section(".pchost")))

/* 32-bit pointer fields in loaded game data, as offsets from game memory, and the
 * byte order of loaded files (pc/game_types.h). */
#include <pc/game_types.h>

/* Pointers on the script machines' 4-byte stack slots (pc/script_ptr.h), and the built-ins'
 * code pointers, which the game keeps in the same kind of 32-bit slot (its BIFFile.h). */
#include <pc/script_ptr.h>
#define GAME_BIF_FUNCTION(entry) (pc::scriptCode<BIFunction>((entry).function))
#define GAME_SET_BIF_FUNCTION(entry, f) ((entry).function = pc::scriptCodeSlot(f))

/* The C and C++ library is the host's. Decomp files that declare their own
 * copies of MSL's declarations (FILE, va_list, placement new, string and stdio
 * prototypes) include the standard headers instead where this is defined. */
#define GAME_HOST_LIBC 1

/* CodeWarrior's PowerPC intrinsics that game code calls (tools/compile_check.py
 * finds them as undeclared). Each is one Gekko instruction on the GameCube.
 * __frsqrte is only an estimate there; callers refine it with Newton steps
 * (include/game/msl_sqrtf.h) or accept its error, so the exact value is a
 * valid result. __cntlzw(0) is 32, which __builtin_clz leaves undefined. */
#ifdef __cplusplus
#define PC_INTRINSIC static inline
#else
#define PC_INTRINSIC static __inline__
#endif
PC_INTRINSIC double __fabs(double x) { return __builtin_fabs(x); }
/* The same as pcFrsqrte (pc/msl_math.h), inlined: sqrtf's Newton steps start from it. */
PC_INTRINSIC double __frsqrte(double x) { return 1.0 / __builtin_sqrt(x); }
PC_INTRINSIC int __abs(int x) { return x < 0 ? -x : x; }
PC_INTRINSIC unsigned int __cntlzw(unsigned int x) { return x ? (unsigned int)__builtin_clz(x) : 32u; }
/* Float to integer as the GameCube converts, where a value can be out of range (C++ leaves that undefined; x86
 * gives 0x80000000, or for unsigned the low bits of a 64-bit conversion). For a PC patch at such a place, found with
 * -fsanitize=float-cast-overflow. pcFloatToInt is fctiwz: NaN and too low give 0x80000000, too high 0x7FFFFFFF.
 * pcFloatToUnsigned is MWCC's runtime __cvt_fp2unsigned (unsigned int casts): below zero gives 0, NaN and 2^32 and
 * up 0xFFFFFFFF. */
PC_INTRINSIC int pcFloatToInt(double x) {
  if (x >= 2147483648.0) return 0x7fffffff;
  if (!(x >= -2147483648.0)) return (int)0x80000000u;
  return (int)x;
}
PC_INTRINSIC unsigned int pcFloatToUnsigned(double x) {
  if (x < 0.0) return 0u;
  if (!(x < 4294967296.0)) return 0xffffffffu;
  if (x < 2147483648.0) return (unsigned int)(int)x;
  return (unsigned int)(int)(x - 2147483648.0) + 0x80000000u;
}
/* A square MWCC leaves unfused. With -fp_contract on it fuses a product into the sum around it (fmadds), except a
 * square of a value it loads from memory: a member, a vector passed by reference or one whose address is taken.
 * There x*x + y*y is fmuls, fmuls, fadds, where clang would fuse one of them. A product in a function of its own is
 * never fused with the sum it is in, so a PC patch spells such a square pcSquare(x). */
PC_INTRINSIC float pcSquare(float x) { return x * x; }
/* A product MWCC computes once and uses in several expressions (a common subexpression): it adds it unfused. */
PC_INTRINSIC float pcMul(float a, float b) { return a * b; }
#undef PC_INTRINSIC

#endif
