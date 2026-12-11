# libscooby.so for the Quest 3 (Android arm64-v8a), driven by Gradle
# (android/app/build.gradle, externalNativeBuild). Builds the same sources as
# pc/CMakeLists.txt (which stays the Windows build and is never included
# here) with the NDK's clang, SDL2 from source, the GLES 3.2 renderer
# (pc/rw/gpu_gles3.cpp, PC_GPU_GLES3) and, when given, FFmpeg and questvr.
#
# Standalone use (what the Gradle build does, without Gradle):
#   cmake -S android/app/src/main/cpp -B <build> -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=<ndk>/build/cmake/android.toolchain.cmake \
#     -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_shared \
#     -DSCOOBY_SDL2_SRC=<SDL2-2.32.10> [-DSCOOBY_TARGET=shell] \
#     [-DSCOOBY_FFMPEG_DIR=<prefix>] [-DSCOOBY_QVR_ANDROID_DIR=H:/questvr-work/android]
#
# SCOOBY_TARGET
#   game   the whole game (needs the 64-bit shards S1-S4, the GLES renderer
#          S5 and arm64 stubs from pc/tools/genstubs.py: SCOOBY_STUBS).
#   shell  only the Android shell's files (shard s6), linked with undefined
#          symbols allowed: proves they cross-compile before the rest lands.
cmake_minimum_required(VERSION 3.22)
project(scooby_android C CXX ASM)

if(NOT ANDROID)
    message(FATAL_ERROR "android/app/src/main/cpp is the Android build; use pc/CMakeLists.txt on Windows.")
endif()

get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(PC ${ROOT}/pc)

set(SCOOBY_TARGET "game" CACHE STRING "game or shell")
set(SCOOBY_SDL2_SRC "" CACHE PATH "SDL2 source tree (2.32.x)")
set(SCOOBY_FFMPEG_DIR "" CACHE PATH "android/tools/build_ffmpeg.sh prefix (<dir>/<abi>/include, lib)")
set(SCOOBY_QVR_ANDROID_DIR "" CACHE PATH "folder with questvr's qvr_android.h")
set(SCOOBY_QUESTVR_INCLUDE "" CACHE PATH "folder with questvr.h (default: found from the two above)")
set(SCOOBY_QUESTVR_DIR "" CACHE PATH "questvr Android prefix: include/, lib/<abi>/libquestvr.so")
set(SCOOBY_STUBS "" CACHE FILEPATH "arm64 stubs_gen.S from pc/tools/genstubs.py (game target)")
# questvr 0.2.11+ ships qvr_android.h with its other headers: an install prefix
# alone (SCOOBY_QUESTVR_DIR) is enough.
if(NOT SCOOBY_QVR_ANDROID_DIR AND SCOOBY_QUESTVR_DIR AND EXISTS "${SCOOBY_QUESTVR_DIR}/include/questvr/qvr_android.h")
    set(SCOOBY_QVR_ANDROID_DIR "${SCOOBY_QUESTVR_DIR}/include/questvr")
endif()

# Paths in the binary relative to the checkout, like the PC build.
add_compile_options(-ffile-prefix-map=${ROOT}=.)

# ---- SDL2 (shared: SDLActivity loads libSDL2.so by name) --------------------
if(NOT SCOOBY_SDL2_SRC OR NOT EXISTS "${SCOOBY_SDL2_SRC}/CMakeLists.txt")
    message(FATAL_ERROR "SCOOBY_SDL2_SRC must point at an SDL2 source tree (Gradle fetches 2.32.10)")
endif()
set(SDL_SHARED ON CACHE BOOL "" FORCE)
set(SDL_STATIC OFF CACHE BOOL "" FORCE)
set(SDL_TEST OFF CACHE BOOL "" FORCE)
set(SDL2_DISABLE_SDL2MAIN ON CACHE BOOL "" FORCE)
add_subdirectory(${SCOOBY_SDL2_SRC} ${CMAKE_BINARY_DIR}/SDL2)

# ---- questvr (Quest VR Core, external) ---------------------------------------
set(QVR_DEFS "")
set(QVR_INCS "")
set(QVR_LIBS "")
if(SCOOBY_QVR_ANDROID_DIR AND EXISTS "${SCOOBY_QVR_ANDROID_DIR}/qvr_android.h")
    set(_qinc "${SCOOBY_QUESTVR_INCLUDE}")
    if(NOT _qinc)
        foreach(c "${SCOOBY_QUESTVR_DIR}/include/questvr" "${SCOOBY_QVR_ANDROID_DIR}"
                  "${SCOOBY_QVR_ANDROID_DIR}/../include/questvr" "${SCOOBY_QVR_ANDROID_DIR}/../dist/questvr-0.2.11/include/questvr")
            if(NOT _qinc AND EXISTS "${c}/questvr.h")
                set(_qinc "${c}")
            endif()
        endforeach()
    endif()
    if(_qinc)
        message(STATUS "questvr Android API: ${SCOOBY_QVR_ANDROID_DIR}/qvr_android.h (questvr.h in ${_qinc})")
        list(APPEND QVR_DEFS PC_HAVE_QVR_ANDROID=1)
        list(APPEND QVR_INCS "${SCOOBY_QVR_ANDROID_DIR}" "${_qinc}" "${_qinc}/..")
    else()
        message(WARNING "qvr_android.h found but no questvr.h: set SCOOBY_QUESTVR_INCLUDE")
    endif()
endif()
if(SCOOBY_QUESTVR_DIR AND EXISTS "${SCOOBY_QUESTVR_DIR}/lib/${ANDROID_ABI}/libquestvr.so")
    message(STATUS "questvr Android library: ${SCOOBY_QUESTVR_DIR}/lib/${ANDROID_ABI}")
    add_library(questvr SHARED IMPORTED)
    set_target_properties(questvr PROPERTIES IMPORTED_LOCATION "${SCOOBY_QUESTVR_DIR}/lib/${ANDROID_ABI}/libquestvr.so")
    list(APPEND QVR_LIBS questvr)
    list(APPEND QVR_INCS "${SCOOBY_QUESTVR_DIR}/include")
    # vr_xr_qvr.cpp's backend: qvr_create_gles on the EGL ES 3.2 context
    # (qvr_android.h). An immersive Quest app has no flat screen, so VR is on
    # by default ([vr] enabled = 0 or --flat still turn it off).
    if(NOT SCOOBY_QVR_ANDROID_DIR OR NOT EXISTS "${SCOOBY_QVR_ANDROID_DIR}/qvr_android.h")
        message(FATAL_ERROR "libquestvr.so given but no qvr_android.h: set SCOOBY_QVR_ANDROID_DIR")
    endif()
    list(APPEND QVR_DEFS PC_HAVE_QUESTVR=1 PC_VR_DEFAULT=1)
    if(EXISTS "${SCOOBY_QUESTVR_DIR}/lib/${ANDROID_ABI}/libopenxr_loader.so")
        add_library(openxr_loader SHARED IMPORTED)
        set_target_properties(openxr_loader PROPERTIES IMPORTED_LOCATION "${SCOOBY_QUESTVR_DIR}/lib/${ANDROID_ABI}/libopenxr_loader.so")
        list(APPEND QVR_LIBS openxr_loader)
    endif()
endif()

# ---- FFmpeg (static, Bink only) ----------------------------------------------
set(FF "${SCOOBY_FFMPEG_DIR}/${ANDROID_ABI}")
set(FF_DEFS "")
set(FF_INCS "")
set(FF_LIBS "")
if(SCOOBY_FFMPEG_DIR AND EXISTS "${FF}/lib/libavcodec.a")
    message(STATUS "FFmpeg: static from ${FF}")
    set(FF_INCS "${FF}/include")
    set(FF_LIBS ${FF}/lib/libavformat.a ${FF}/lib/libavcodec.a ${FF}/lib/libswscale.a
        ${FF}/lib/libswresample.a ${FF}/lib/libavutil.a)
else()
    message(STATUS "FFmpeg: none (movies skipped; android/tools/build_ffmpeg.sh builds it)")
    set(FF_DEFS PC_NO_FFMPEG=1)
endif()

set(GAME_INCS ${PC}/include ${ROOT}/include ${ROOT}/src/Core/x ${ROOT}/src/Core/gc ${ROOT}/src/Game)
set(GAME_DEFS PC_PORT=1 VERSION_GIHE78 BUILD_VERSION=0)
set(SYS_LIBS GLESv3 EGL android log m dl)
# Static archives (FFmpeg, the game, rl_achievements) stay private to
# libscooby.so: their symbols are not exported, so they are not preemptible and
# FFmpeg's aarch64 assembly (non-PIC adrp to ff_tx_tab_*) links.
set(SCOOBY_LINK_OPTS -Wl,--exclude-libs,ALL)

# The shard s6 files (SHARDS.toml s6_android_shell).
set(SHELL_SOURCES
    ${PC}/src/platform_android.cpp
    ${PC}/src/main.cpp
    ${PC}/src/audio_sdl.cpp
    ${PC}/src/fmv.cpp
    ${PC}/src/gc_lowmem.cpp
    ${PC}/src/fpcheck.cpp
    ${PC}/rw/rw_engine.cpp)

if(SCOOBY_TARGET STREQUAL "shell")
    add_library(scooby SHARED ${SHELL_SOURCES})
    target_include_directories(scooby PRIVATE ${PC}/rw ${GAME_INCS} ${FF_INCS} ${QVR_INCS})
    target_compile_definitions(scooby PRIVATE ${GAME_DEFS} PC_GPU_GLES3=1 ${FF_DEFS} ${QVR_DEFS})
    target_compile_options(scooby PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17> -g -O1 -Wall
        -Wno-unused-function -Wno-unused-variable -Werror=implicit-function-declaration)
    # The rest of the game is not linked in this check: let it stay undefined.
    target_link_options(scooby PRIVATE -Wl,-z,undefs ${SCOOBY_LINK_OPTS})
    target_link_libraries(scooby PRIVATE SDL2 ${FF_LIBS} ${QVR_LIBS} ${SYS_LIBS})
    return()
elseif(NOT SCOOBY_TARGET STREQUAL "game")
    message(FATAL_ERROR "SCOOBY_TARGET must be game or shell")
endif()

# ---- the game ------------------------------------------------------------------
include(CheckCXXCompilerFlag)
file(GLOB GAME_SOURCES
    ${ROOT}/src/Core/x/*.cpp
    ${ROOT}/src/Core/gc/*.cpp ${ROOT}/src/Core/gc/*.c
    ${ROOT}/src/Game/*.cpp)
list(FILTER GAME_SOURCES EXCLUDE REGEX "/src/Core/gc/(iFMV\\.cpp|iRad3D\\.c)$")
set_source_files_properties(${GAME_SOURCES} PROPERTIES LANGUAGE CXX)
add_library(scoobygame STATIC ${GAME_SOURCES})
target_include_directories(scoobygame PUBLIC ${GAME_INCS})
target_compile_definitions(scoobygame PUBLIC ${GAME_DEFS})
set(GAME_FLAGS -w -g -O1 -fno-strict-aliasing -fPIC)
check_cxx_compiler_flag(-fno-unreachable-traps HAVE_NO_UNREACHABLE_TRAPS)
if(HAVE_NO_UNREACHABLE_TRAPS)
    list(APPEND GAME_FLAGS -fno-unreachable-traps)
endif()
target_compile_options(scoobygame PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++98 -fpermissive>
    # Decompiled code: signed char like the GameCube's (unsigned on arm64 by
    # default), and missing returns must not become traps.
    -fsigned-char -Wno-return-type
    ${GAME_FLAGS}
    -include ${PC}/include/pc_compat.h)

add_subdirectory(${PC}/third_party/rl-achievements ${CMAKE_BINARY_DIR}/rl-achievements)

file(GLOB PC_SOURCES ${PC}/src/*.cpp ${PC}/rw/*.cpp)
# GLES 3.2 renderer instead of desktop GL.
list(FILTER PC_SOURCES EXCLUDE REGEX "/rw/gpu_gl\\.cpp$")
if(SCOOBY_STUBS)
    list(APPEND PC_SOURCES ${SCOOBY_STUBS})
elseif(EXISTS "${CMAKE_BINARY_DIR}/stubs_gen.S")
    list(APPEND PC_SOURCES "${CMAKE_BINARY_DIR}/stubs_gen.S")
else()
    # pc/src/stubs_gen.S is x86 assembly; arm64 stubs come from genstubs.py.
    message(WARNING "no arm64 stubs (SCOOBY_STUBS): unimplemented SDK functions will be link errors")
endif()
add_library(scooby SHARED ${PC_SOURCES})
target_include_directories(scooby PRIVATE ${PC}/include ${PC}/rw ${FF_INCS} ${QVR_INCS})
target_compile_definitions(scooby PRIVATE PC_GPU_GLES3=1 ${FF_DEFS} ${QVR_DEFS})
target_compile_options(scooby PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++17> -g -O1 -fsigned-char)
target_link_libraries(scooby PRIVATE scoobygame SDL2 rl_achievements ${FF_LIBS} ${QVR_LIBS} ${SYS_LIBS})
target_link_options(scooby PRIVATE ${SCOOBY_LINK_OPTS})
