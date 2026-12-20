// The Microsoft Visual C++ runtime, which the prebuilt DLLs (SDL, Dawn, the shader compiler, nod) need. The .exe
// loads those DLLs only after vc_runtime.cpp has checked for the runtime, at start, before any other code of the
// game's runs: where it is missing or too old, a player is asked whether to install it (downloaded from Microsoft), and
// a test run prints why it can't start.
#pragma once

namespace pc {

// What the check found, for the log: "14.51.36247 (needs 14.51)".
const char* vcRuntimeSummary();

}  // namespace pc
