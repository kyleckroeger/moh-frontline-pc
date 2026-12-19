# The game executable: the decomp's game source as tools/game_src.py prepares it,
# the PC SDK, Aurora and the host entry point.

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Unsaved edits in build/gen/game stop `prepare`; build them as they are.
execute_process(COMMAND ${Python3_EXECUTABLE} "${PROJECT_SOURCE_DIR}/tools/game_src.py" prepare
  RESULT_VARIABLE _prepared ERROR_VARIABLE _why)
if (NOT _prepared EQUAL 0)
  if (NOT EXISTS "${PROJECT_SOURCE_DIR}/build/gen/game/src")
    message(FATAL_ERROR "tools/game_src.py prepare: ${_why}")
  endif ()
  message(WARNING "building build/gen/game as it is: ${_why}")
endif ()
execute_process(COMMAND ${Python3_EXECUTABLE} "${PROJECT_SOURCE_DIR}/tools/gen_sources.py" COMMAND_ERROR_IS_FATAL ANY)

set(PC_GEN "${PROJECT_SOURCE_DIR}/build/gen")
set(PC_GAME_DIR "${PC_GEN}/game")  # the prepared game source
set(DECOMP_DIR_REAL "${DECOMP_DIR}")
set(DECOMP_DIR "${PC_GAME_DIR}")  # the list's paths are under DECOMP_DIR
include("${PC_GEN}/decomp_sources.cmake")
set(DECOMP_DIR "${DECOMP_DIR_REAL}")

# Debug-style checks (32-bit pointers outside game memory) stay on in optimised builds.
option(PC_GAME_CHECKS "Check every pointer stored in a 32-bit field" ON)

add_library(moh_game OBJECT ${DECOMP_SOURCES})
set_source_files_properties(${DECOMP_SOURCES} PROPERTIES LANGUAGE CXX)
target_compile_options(moh_game PRIVATE -x c++ ${DECOMP_GAME_CXX_STD} ${DECOMP_GAME_FLAGS} -w
  "SHELL:-include \"${DECOMP_GAME_PRELUDE}\"")
# Local variables the game leaves unset start as zero. On the GameCube they held whatever the stack had, the same every
# run; here that can be halves of host addresses, which differ each run and end up in game memory when such a value
# is copied (CVector3's unused fourth float, say).
target_compile_options(moh_game PRIVATE -ftrivial-auto-var-init=zero)
if (PC_GAME_CHECKS)
  target_compile_options(moh_game PRIVATE -UNDEBUG)
endif ()
# The port's headers, Aurora's, the game's, then the decomp's (tools/game_flags.py).
target_include_directories(moh_game PRIVATE "${PROJECT_SOURCE_DIR}/pc/sdk/include" "${AURORA_DIR}/include"
  "${PC_GAME_DIR}/include" "${DECOMP_DIR}/include")
# The host's main() calls it.
set_source_files_properties("${PC_GAME_DIR}/src/game/Moh2.cpp" PROPERTIES COMPILE_DEFINITIONS main=pcGameMain)

add_executable(moh_frontline main.cpp options.cpp restart.cpp start_level.cpp frame_log.cpp frame_dump.cpp audio_output.cpp bindings.cpp keyboard.cpp mouse.cpp smooth_view.cpp
  object_blend.cpp blend_math.cpp focus_pause.cpp
  draw_tags.cpp
  fingerprint.cpp crash.cpp profiler.cpp
  game_memory.cpp game_data.cpp moh_frontline.rc)
set_source_files_properties(moh_frontline.rc PROPERTIES OBJECT_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/moh_frontline.manifest;${CMAKE_CURRENT_SOURCE_DIR}/moh_frontline.ico;${CMAKE_CURRENT_SOURCE_DIR}/version.h")
target_link_libraries(moh_frontline PRIVATE moh_game pc_sdk
  aurora::core aurora::os aurora::gx aurora::vi aurora::dvd aurora::card aurora::pad aurora::si aurora::mtx psapi)

# The .exe and the DLLs it needs, alone in a folder that runs from anywhere.
set(_dist "${PROJECT_BINARY_DIR}/moh-frontline")
set_target_properties(moh_frontline PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_dist}")
include("${AURORA_DIR}/cmake/AuroraCopyRuntimeDLLs.cmake")
aurora_copy_runtime_dlls(moh_frontline)

# The debug info goes in moh_frontline.debug next to the .exe, which names it (.gnu_debuglink), so llvm-symbolizer
# still finds function names and source lines for crash backtraces and profiles. The .exe keeps its symbol table.
set(_objcopy "${LLVM_MINGW}/bin/llvm-objcopy")
add_custom_command(TARGET moh_frontline POST_BUILD
  COMMAND "${_objcopy}" --only-keep-debug "$<TARGET_FILE:moh_frontline>" "${_dist}/moh_frontline.debug"
  COMMAND "${_objcopy}" --strip-debug --add-gnu-debuglink=moh_frontline.debug "$<TARGET_FILE:moh_frontline>"
  WORKING_DIRECTORY "${_dist}"
  COMMENT "Moving moh_frontline.exe's debug info to moh_frontline.debug"
  VERBATIM)

# cmake --install build/windows --prefix FOLDER
install(DIRECTORY "${_dist}/" DESTINATION .)
