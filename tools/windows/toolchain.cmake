# Windows x64 from Linux: the host's clang targeting MSVC, lld-link, and the MSVC C runtime and Windows SDK as xwin
# lays them out (tools/build-windows.sh sets everything up under BLACK_WIN_DEPS)
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

if(NOT DEFINED ENV{BLACK_WIN_DEPS})
    message(FATAL_ERROR "BLACK_WIN_DEPS names the folder tools/build-windows.sh prepared")
endif()
set(BLACK_WIN_DEPS $ENV{BLACK_WIN_DEPS})
set(XWIN ${BLACK_WIN_DEPS}/xwin)

# toolchain/bin holds clang and clang++ (the host's) beside the Windows clang.exe and lld-link.exe: the SDK takes the
# compiler's folder for the tools a release carries for the first start's compile (sdk/cmake/XbeRecomp.cmake), and
# Wine runs lld-link.exe there when the build makes an import library
set(CMAKE_C_COMPILER ${BLACK_WIN_DEPS}/toolchain/bin/clang)
set(CMAKE_CXX_COMPILER ${BLACK_WIN_DEPS}/toolchain/bin/clang++)
set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_RC_COMPILER llvm-rc)
set(CMAKE_AR llvm-ar)
set(CMAKE_RANLIB llvm-ranlib)
set(CMAKE_MT llvm-mt)
set(CMAKE_LINKER lld-link)
# the build runs the Windows recompiler it makes through Wine
set(CMAKE_CROSSCOMPILING_EMULATOR wine)
# the static release C runtime in every configuration, test compiles included: BLACK.exe and xbe_recomp.exe carry it,
# so a player installs no Visual C++ Redistributable (xwin brings no debug runtime)
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)
set(CMAKE_TRY_COMPILE_CONFIGURATION Release)

# clang's own headers first: MSVC's intrinsic headers declare _mm_* as functions the MSVC compiler provides
execute_process(COMMAND ${CMAKE_C_COMPILER} -print-resource-dir OUTPUT_VARIABLE BLACK_CLANG_RESOURCES
                OUTPUT_STRIP_TRAILING_WHITESPACE)
set(BLACK_WIN_INCLUDES ${BLACK_CLANG_RESOURCES}/include ${XWIN}/crt/include ${XWIN}/sdk/include/ucrt ${XWIN}/sdk/include/um ${XWIN}/sdk/include/shared
    ${XWIN}/sdk/include/winrt)
# x86-64-v2 as the presets build for (CMakePresets.json)
set(BLACK_WIN_FLAGS "-march=x86-64-v2")
set(BLACK_RC_FLAGS "")
foreach(dir ${BLACK_WIN_INCLUDES})
    string(APPEND BLACK_WIN_FLAGS " -isystem ${dir}")
    string(APPEND BLACK_RC_FLAGS " -I ${dir}")
endforeach()
set(CMAKE_C_FLAGS_INIT "${BLACK_WIN_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${BLACK_WIN_FLAGS}")
set(CMAKE_RC_FLAGS_INIT "${BLACK_RC_FLAGS}")
set(BLACK_WIN_LINK "-fuse-ld=lld -Wl,/libpath:${XWIN}/crt/lib/x86_64 -Wl,/libpath:${XWIN}/sdk/lib/um/x86_64 -Wl,/libpath:${XWIN}/sdk/lib/ucrt/x86_64")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${BLACK_WIN_LINK}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${BLACK_WIN_LINK}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${BLACK_WIN_LINK}")

set(CMAKE_FIND_ROOT_PATH ${BLACK_WIN_DEPS})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
