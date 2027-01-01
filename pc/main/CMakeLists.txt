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

# The decomp's parity trace (research/probes/parity_trace.cpp), compiled as game code: a copy until the
# decomp pin moves past the commit that adds it.
set(PC_PARITY_TRACE "${PROJECT_SOURCE_DIR}/pc/parity/parity_trace.cpp")
add_library(moh_game OBJECT ${DECOMP_SOURCES})
# The trace is test code built like the game's, but in a library of its own, linked after it, and with its globals
# outside the game's sections (PC_NOT_GAME_STATE): adding to it never moves the game's globals or constants, so the
# golden fingerprints stay valid.
# The save format's conversion (pc/save) is built the same way: it needs the game's layout and is not game state.
# So is the settings overlay's way to the game's own options (pc/game/game_options.cpp).
add_library(moh_parity OBJECT "${PC_PARITY_TRACE}" "${PROJECT_SOURCE_DIR}/pc/save/save_format.cpp"
  "${PROJECT_SOURCE_DIR}/pc/parity/bot.cpp" "${PROJECT_SOURCE_DIR}/pc/game/game_options.cpp")
target_compile_definitions(moh_parity PRIVATE PC_NOT_GAME_STATE)
set_source_files_properties(${DECOMP_SOURCES} "${PC_PARITY_TRACE}" "${PROJECT_SOURCE_DIR}/pc/save/save_format.cpp"
  "${PROJECT_SOURCE_DIR}/pc/parity/bot.cpp" "${PROJECT_SOURCE_DIR}/pc/game/game_options.cpp"
  PROPERTIES LANGUAGE CXX)
foreach (lib moh_game moh_parity)
  # The objects' .bss and .data (the guard variables of function-local statics, the parity trace's state) go to
  # sections of the port's own, which the in-place restart puts back (tools/game_object.py).
  set_property(TARGET ${lib} PROPERTY CXX_COMPILER_LAUNCHER ${Python3_EXECUTABLE}
    "${PROJECT_SOURCE_DIR}/tools/game_object.py")
  # -ftrivial-auto-var-init=zero: local variables the game leaves unset start as zero. On the GameCube they held
  # whatever the stack had, the same every run; here that can be halves of host addresses, which differ each run and
  # end up in game memory when such a value is copied (CVector3's unused fourth float, say).
  target_compile_options(${lib} PRIVATE -x c++ ${DECOMP_GAME_CXX_STD} ${DECOMP_GAME_FLAGS} -w
    "SHELL:-include \"${DECOMP_GAME_PRELUDE}\"" -ftrivial-auto-var-init=zero)
  if (PC_GAME_CHECKS)
    target_compile_options(${lib} PRIVATE -UNDEBUG)
  endif ()
  # The port's headers, Aurora's, the game's, then the decomp's (tools/game_flags.py).
  target_include_directories(${lib} PRIVATE "${PROJECT_SOURCE_DIR}/pc/sdk/include" "${AURORA_DIR}/include"
    "${PC_GAME_DIR}/include" "${DECOMP_DIR}/include")
endforeach ()
# Fused multiply-add where MWCC fused it (-fp_contract on); the rest are built with -ffp-contract=off
# (tools/game_flags.py).
set_property(SOURCE ${DECOMP_FP_CONTRACT_SOURCES} APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=on)
# The host's main() calls it.
set_source_files_properties("${PC_GAME_DIR}/src/game/Moh2.cpp" PROPERTIES COMPILE_DEFINITIONS main=pcGameMain)

add_executable(moh_frontline main.cpp game_fixes.cpp options.cpp restart.cpp inplace_restart.cpp process_usage.cpp start_level.cpp parity.cpp frame_log.cpp perf_log.cpp frame_dump.cpp audio_output.cpp bindings.cpp keyboard.cpp mouse.cpp movie_picture.cpp menu_mouse.cpp pause_settings.cpp quit_game.cpp first_start.cpp screen_skip.cpp name_entry.cpp game_keys.cpp mission_names.cpp smooth_view.cpp loading_text.cpp settings_legend.cpp game_layer.cpp
  object_blend.cpp vertex_blend.cpp blend_math.cpp focus_pause.cpp settings.cpp log_file.cpp disc_check.cpp window_state.cpp
  draw_tags.cpp prompts.cpp page_prompts.cpp keycaps.cpp pad_devices.cpp pad_glyphs.cpp pad_play.cpp user_settings.cpp settings_overlay.cpp cheats.cpp widescreen.cpp wide_pass.cpp present_filter.cpp motion_blur.cpp
  fingerprint.cpp crash.cpp profiler.cpp console.cpp wasapi_output.cpp audio_probe.cpp vc_runtime.cpp
  game_memory.cpp game_data.cpp moh_frontline.rc)
# The commit the build is from (git_version.h, PC_GIT_HASH), checked at every build.
set(_git_version "${CMAKE_CURRENT_BINARY_DIR}/generated/git_version.h")
add_custom_target(pc_git_version BYPRODUCTS "${_git_version}"
  COMMAND "${CMAKE_COMMAND}" -DSOURCE=${PROJECT_SOURCE_DIR} -DOUT=${_git_version}
    -P "${CMAKE_CURRENT_SOURCE_DIR}/git_version.cmake"
  COMMENT "Noting the commit" VERBATIM)
add_dependencies(moh_frontline pc_git_version)
target_include_directories(moh_frontline PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
set_source_files_properties(moh_frontline.rc PROPERTIES OBJECT_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/moh_frontline.manifest;${CMAKE_CURRENT_SOURCE_DIR}/common_controls.manifest;${CMAKE_CURRENT_SOURCE_DIR}/moh_frontline.ico;${CMAKE_CURRENT_SOURCE_DIR}/version.h")
target_link_libraries(moh_frontline PRIVATE moh_game moh_parity pc_sdk
  aurora::core aurora::os aurora::gx aurora::vi aurora::dvd aurora::card aurora::pad aurora::si aurora::mtx psapi
  imgui dbghelp bcrypt ole32 uuid shell32 avrt version winhttp wintrust crypt32)  # nod comes with aurora::dvd
# The DLLs that need the Visual C++ runtime load when first used, not with the .exe, so that vc_runtime.cpp can check
# for the runtime first (and offer to install it) instead of Windows refusing to start the game. vc_runtime.cpp loads
# them right after the check, as Windows did before. tools/package.py checks that nothing else loads the runtime.
foreach (_dll IN ITEMS SDL3.dll webgpu_dawn.dll nod.dll)
  target_link_options(moh_frontline PRIVATE "-Wl,--delayload=${_dll}")
endforeach ()

# The .exe and the DLLs it needs, alone in a folder that runs from anywhere.
set(_dist "${PROJECT_BINARY_DIR}/moh-frontline")
# A Windows program, not a console one, so players get no console window; console.cpp writes to the terminal or pipe
# it was started from, if any.
set_target_properties(moh_frontline PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${_dist}" WIN32_EXECUTABLE TRUE)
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

# The pipelines the game draws with (tools/pipeline_seed.py), next to the .exe: Aurora merges them into the
# player's pipeline cache and compiles them all at start, so a new install doesn't compile them mid-game.
set(_seed "${PROJECT_SOURCE_DIR}/pc/aurora/initial_pipeline_cache.db")
add_custom_command(OUTPUT "${_dist}/initial_pipeline_cache.db"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_seed}" "${_dist}/initial_pipeline_cache.db"
  DEPENDS "${_seed}" COMMENT "Copying the initial pipeline cache" VERBATIM)
add_custom_target(initial_pipeline_cache ALL DEPENDS "${_dist}/initial_pipeline_cache.db")

# THIRD_PARTY_NOTICES.md and the license texts it names, in the release folder.
include(FetchContent)
set(_licenses
  "${AURORA_DIR}/LICENSE" Aurora.txt
  "${LLVM_MINGW}/LICENSE.TXT" LLVM.txt
  "${LLVM_MINGW}/x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt" mingw-w64-runtime.txt
  "${LLVM_MINGW}/x86_64-w64-mingw32/share/mingw32/COPYING.winpthreads.txt" winpthreads.txt)
foreach (_kept IN ITEMS Dawn Dawn-third-party DirectXShaderCompiler DirectXShaderCompiler-third-party dxil nod magic_enum mssg-mpeg2decode libogc fdlibm)
  list(APPEND _licenses "${PROJECT_SOURCE_DIR}/pc/licenses/${_kept}.txt" ${_kept}.txt)
endforeach ()
foreach (_dep IN ITEMS sdl3_prebuilt:licenses/SDL3/LICENSE.txt:SDL3 abseil-cpp:LICENSE:abseil imgui:LICENSE.txt:imgui
    freetype:docs/FTL.TXT:FreeType-FTL fmt:LICENSE:fmt xxhash:LICENSE:xxHash zstd:LICENSE:zstd tracy:LICENSE:Tracy
    nlohmann_json:LICENSE.MIT:nlohmann_json png:LICENSE:libpng zlib:LICENSE.md:zlib-ng)
  string(REPLACE ":" ";" _dep "${_dep}")
  list(GET _dep 0 _name)
  list(GET _dep 1 _file)
  list(GET _dep 2 _as)
  FetchContent_GetProperties(${_name} SOURCE_DIR _source)
  list(APPEND _licenses "${_source}/${_file}" ${_as}.txt)
endforeach ()
set(_copies COMMAND "${CMAKE_COMMAND}" -E make_directory "${_dist}/licenses"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md" "${_dist}")
set(_outputs "${_dist}/THIRD_PARTY_NOTICES.md")
set(_inputs "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md")
while (_licenses)
  list(POP_FRONT _licenses _from _as)
  if (NOT EXISTS "${_from}")
    message(FATAL_ERROR "license text not found: ${_from}")
  endif ()
  list(APPEND _copies COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_from}" "${_dist}/licenses/${_as}")
  list(APPEND _outputs "${_dist}/licenses/${_as}")
  list(APPEND _inputs "${_from}")
endwhile ()
add_custom_command(OUTPUT ${_outputs} ${_copies} DEPENDS ${_inputs} COMMENT "Copying third-party notices" VERBATIM)
add_custom_target(third_party_notices ALL DEPENDS ${_outputs})

# cmake --install build/windows --prefix FOLDER
install(DIRECTORY "${_dist}/" DESTINATION .)

# The host's own parts that need no game: settings, bindings, button prompt text and the keycap art.
if (PC_BUILD_TESTS)
  add_executable(pc_main_tests tests/main_tests.cpp user_settings.cpp settings.cpp bindings.cpp menu_mouse.cpp screen_skip.cpp name_entry.cpp prompts.cpp page_prompts.cpp
    keycaps.cpp pad_devices.cpp pad_glyphs.cpp pad_play.cpp mission_names.cpp loading_text.cpp game_layer.cpp)
  target_link_libraries(pc_main_tests PRIVATE pc_sdk imgui aurora::core aurora::gx aurora::vi aurora::pad)
  target_compile_options(pc_main_tests PRIVATE -UNDEBUG)
  set_target_properties(pc_main_tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/pc_main_tests")
  aurora_copy_runtime_dlls(pc_main_tests)
  foreach (name IN ITEMS settings.values_are_checked settings.round_trip_through_settings_ini settings.presets_set_and_show settings.first_start_asks_once_and_sets_the_choice settings.modern_from_an_older_version_gets_bug_fixes
      bindings.rebinding_round_trips_through_bindings_ini bindings.mouse_buttons_as_named bindings.two_keys_and_one_ctrl bindings.lean_keys_layout_migrates_to_classic bindings.removed_grenade_key_is_dropped name_entry.every_key_reached_as_the_script_moves
      name_entry.key_caps_in_rows_apart loading_text.reads_and_lays_out_a_game_font
      settings.help_is_short_and_per_choice cheats.one_switch_per_flag_with_short_help
      prompts.text_names_the_bound_keys prompts.follow_the_controller_in_use pad.sticks_shape_evenly pad.buttons_drive_the_game_and_rebind
      keycaps.draw_and_encode prompts.journal_buttons_painted_over screen_skip.presses_a_through_the_new_game_layout_pick prompts.game_key_cut_from_a_picture
      mission_names.read_from_the_mission_log
      settings.read_any_encoding_and_never_overwrite_unreadable bindings.read_any_encoding_and_never_overwrite_unreadable)
    add_test(NAME ${name} COMMAND pc_main_tests ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 20)
  endforeach ()
endif ()
