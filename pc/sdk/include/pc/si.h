#ifndef PC_SI_H
#define PC_SI_H

/* Controller sampling calls that Aurora's PAD and SI headers don't declare.
 * The signatures are the SDK's. */

#include <dolphin/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*PADSamplingCallback)(void);
PADSamplingCallback PADSetSamplingCallback(PADSamplingCallback callback);
void SISetSamplingRate(u32 msec);

#ifdef __cplusplus
}
#endif

#endif
