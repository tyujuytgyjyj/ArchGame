# Windows x64 cross toolchain that needs only Python + `pip install ziglang` (used for the compile/link check of
# archgame.exe and archgame_dev.exe from Linux). Usage:
#   cmake -S . -B build_win -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=tools/package/toolchain-win64-zig.cmake
#   cmake --build build_win --target archgame archgame_dev
# The result has been linked, never run (no Windows / GPU available when it was built).
get_filename_component(_ZIG_DIR "${CMAKE_CURRENT_LIST_DIR}/zig" ABSOLUTE)
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER ${_ZIG_DIR}/zcc)
set(CMAKE_CXX_COMPILER ${_ZIG_DIR}/zcxx)
set(CMAKE_AR ${_ZIG_DIR}/zar)
set(CMAKE_RANLIB ${_ZIG_DIR}/zranlib)
set(CMAKE_RC_COMPILER ${_ZIG_DIR}/zrc)
set(CMAKE_RC_COMPILER_WORKS TRUE)
set(CMAKE_C_COMPILER_WORKS TRUE)
set(CMAKE_CXX_COMPILER_WORKS TRUE)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_RC_COMPILE_OBJECT "<CMAKE_RC_COMPILER> /:output-format coff /fo <OBJECT> <SOURCE>")
set(CMAKE_EXECUTABLE_SUFFIX .exe)
