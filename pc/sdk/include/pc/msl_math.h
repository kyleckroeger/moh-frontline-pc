#ifndef PC_MSL_MATH_H
#define PC_MSL_MATH_H

/* The GameCube C library's (MSL's) maths functions, which give the bits the original gives (pc/sdk/msl/math.cpp).
 * pc/game_prelude.h gives game code these under the standard names. */

#ifdef __cplusplus
extern "C" {
#endif

double pcMslSin(double x);
double pcMslCos(double x);
double pcMslTan(double x);
double pcMslAtan(double x);
double pcMslAtan2(double y, double x);
double pcMslAcos(double x);
double pcMslAsin(double x);
double pcMslPow(double x, double y);
double pcMslFmod(double x, double y);
double pcMslFloor(double x);
/* MSL's inline sqrt: four Newton steps from frsqrte. */
double pcMslSqrt(double x);

/* The Gekko's frsqrte, a reciprocal square root estimate that every caller in the game refines with Newton steps
 * (three in sqrtf, four in sqrt). The Gekko's estimate table isn't published, so this is 1/sqrt(x) rounded twice;
 * after the Newton steps the results differ from the original's only in the last bits of a double. */
double pcFrsqrte(double x);

#ifdef __cplusplus
}
#endif

#endif
