cmake_minimum_required(VERSION 3.25)
project(moh_frontline_pc LANGUAGES C CXX RC)

if (NOT MINGW)
  message(FATAL_ERROR "Configure with -DCMAKE_TOOLCHAIN_FILE=cmake/windows-x64.cmake")
endif ()

option(PC_BUILD_GAME "Build the game and Aurora, not only the PC SDK and its tests" ON)
option(PC_BUILD_TESTS "Build the PC SDK's tests" ON)

if (NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif ()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# The C++ runtime goes inside each .exe. The stack size is the main thread's and
# every std::thread's; Windows only commits what a thread uses.
add_link_options(-static -Wl,--stack,8388608)

if (PC_BUILD_TESTS)
  enable_testing()
endif ()

set(DECOMP_DIR "${PROJECT_SOURCE_DIR}/extern/decomp")
set(AURORA_DIR "${PROJECT_SOURCE_DIR}/extern/aurora")

add_subdirectory(pc/sdk)

if (PC_BUILD_GAME)
  set(AURORA_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
  set(AURORA_ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(AURORA_ENABLE_THP OFF CACHE BOOL "" FORCE)
  # Aurora's prebuilt packages name their files as MSVC does: nod.dll and nod.lib.
  set(CMAKE_SHARED_LIBRARY_PREFIX "")
  set(CMAKE_IMPORT_LIBRARY_PREFIX "")
  set(CMAKE_IMPORT_LIBRARY_SUFFIX ".lib")
  # The port's changes to Aurora are one patch, applied to the submodule's working tree here. To change them, edit
  # extern/aurora and save its diff: git -C extern/aurora diff > pc/aurora/aurora.patch
  set(_aurora_patch "${PROJECT_SOURCE_DIR}/pc/aurora/aurora.patch")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_aurora_patch}")
  execute_process(COMMAND git -C "${AURORA_DIR}" apply --reverse --check "${_aurora_patch}"
    RESULT_VARIABLE _aurora_patched OUTPUT_QUIET ERROR_QUIET)
  if (NOT _aurora_patched EQUAL 0)
    execute_process(COMMAND git -C "${AURORA_DIR}" apply "${_aurora_patch}" RESULT_VARIABLE _applied ERROR_VARIABLE _why)
    if (NOT _applied EQUAL 0)
      message(FATAL_ERROR "pc/aurora/aurora.patch doesn't apply to extern/aurora: ${_why}")
    endif ()
  endif ()
  add_subdirectory(extern/aurora EXCLUDE_FROM_ALL)
  foreach (_target IN ITEMS core os card gx vi dvd pad si mtx)
    target_include_directories(aurora_${_target} SYSTEM BEFORE PRIVATE cmake/windows-headers)
  endforeach ()
  # Aurora names two libraries as MSVC does. MinGW's is in lower case, and it has comsuppw's
  # code in its headers.
  foreach (_property IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
    get_target_property(_libraries aurora_core ${_property})
    string(REPLACE "DXGI.lib" "dxgi" _libraries "${_libraries}")
    string(REPLACE "comsuppw.lib" "oleaut32" _libraries "${_libraries}")
    set_property(TARGET aurora_core PROPERTY ${_property} "${_libraries}")
  endforeach ()
  add_subdirectory(pc/main)
endif ()
