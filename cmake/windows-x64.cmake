# Builds the Windows .exe from WSL with llvm-mingw
# (https://github.com/mstorsjo/llvm-mingw), unpacked in build/tools/llvm-mingw
# or wherever LLVM_MINGW points.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

if (NOT LLVM_MINGW)
  if (DEFINED ENV{LLVM_MINGW})
    set(LLVM_MINGW "$ENV{LLVM_MINGW}")
  else ()
    set(LLVM_MINGW "${CMAKE_CURRENT_LIST_DIR}/../build/tools/llvm-mingw")
  endif ()
endif ()
get_filename_component(LLVM_MINGW "${LLVM_MINGW}" ABSOLUTE)
set(CMAKE_TRY_COMPILE_PLATFORM_VARIABLES LLVM_MINGW)

set(CMAKE_C_COMPILER "${LLVM_MINGW}/bin/x86_64-w64-mingw32-clang")
set(CMAKE_CXX_COMPILER "${LLVM_MINGW}/bin/x86_64-w64-mingw32-clang++")
set(CMAKE_RC_COMPILER "${LLVM_MINGW}/bin/x86_64-w64-mingw32-windres")

set(CMAKE_FIND_ROOT_PATH "${LLVM_MINGW}/x86_64-w64-mingw32")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

# pkg-config would offer the WSL's own libraries.
set(PKG_CONFIG_EXECUTABLE "" CACHE FILEPATH "" FORCE)
set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig ON)
