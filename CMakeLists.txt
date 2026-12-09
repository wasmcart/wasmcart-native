cmake_minimum_required(VERSION 3.16)
project(wasmcart-native C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)

# MSVC: force C++20, proper __cplusplus, and static CRT (match libnode)
if(MSVC)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/std:c++20>" "$<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>")
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# ─── Node.js / libnode ───────────────────────────────────────────────────

set(LIBNODE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/deps/libnode" CACHE PATH "Path to libnode.a + headers")

if(NOT EXISTS "${LIBNODE_DIR}/libnode.a" AND NOT EXISTS "${LIBNODE_DIR}/libnode.lib")
    message(FATAL_ERROR "libnode not found at ${LIBNODE_DIR}\n"
        "Download from: https://github.com/wasmcart/build-libnode/releases\n"
        "  mkdir -p deps/libnode && curl -sL <url>/libnode-linux-x86_64.tar.gz | tar xz -C deps/libnode")
endif()

# ─── Source files ────────────────────────────────────────────────────────

set(LIBWASMCART_SOURCES
    src/cart_host.cpp
    src/gl_imports.cpp
    src/wgpu_imports.cpp
    src/code_cache.cpp
    src/wgpu_gl_share.cpp
    src/gl_procs.c
    src/gl_track.c
    src/asset_loader.c
    deps/miniz.c
    deps/cJSON.c
)

# ─── libwasmcart (static core library) ──────────────────────────────────

add_library(wasmcart STATIC ${LIBWASMCART_SOURCES})
target_include_directories(wasmcart PUBLIC include)
target_include_directories(wasmcart PRIVATE
    src
    deps
    ${LIBNODE_DIR}/include
)
if(WIN32)
    target_link_libraries(wasmcart PUBLIC ${LIBNODE_DIR}/libnode.lib winmm dbghelp ws2_32 crypt32 iphlpapi psapi userenv bcrypt)
elseif(APPLE)
    # libnode's crypto reads the macOS keychain (ReadMacOSKeychainCertificates,
    # kSecPolicyAppleSSL), so Security and CoreFoundation are libnode's
    # dependencies, not SDL's. They were only listed in the SDL2_STATIC branch
    # below, which does not run when SDL comes from Homebrew -- so every macOS
    # CI build failed at link with "symbol(s) not found for architecture".
    target_link_libraries(wasmcart PUBLIC ${LIBNODE_DIR}/libnode.a pthread dl m
        "-framework Security" "-framework CoreFoundation")
else()
    target_link_libraries(wasmcart PUBLIC ${LIBNODE_DIR}/libnode.a pthread dl m)
endif()

# GLES3 + EGL — use ANGLE on macOS/Windows, system libs on Linux
set(ANGLE_DIR "" CACHE PATH "Path to ANGLE (lib/ + include/)")
if(ANGLE_DIR AND EXISTS "${ANGLE_DIR}/include")
    message(STATUS "Using ANGLE from: ${ANGLE_DIR}")
    target_include_directories(wasmcart PUBLIC ${ANGLE_DIR}/include)
    if(APPLE)
        target_link_libraries(wasmcart PUBLIC
            ${ANGLE_DIR}/lib/libEGL.dylib
            ${ANGLE_DIR}/lib/libGLESv2.dylib)
    elseif(WIN32)
        target_link_libraries(wasmcart PUBLIC
            ${ANGLE_DIR}/lib/libEGL.lib
            ${ANGLE_DIR}/lib/libGLESv2.lib)
    endif()
else()
    find_library(GLESV2_LIB GLESv2)
    find_library(EGL_LIB_FOR_WASMCART EGL)
    if(GLESV2_LIB)
        target_link_libraries(wasmcart PUBLIC ${GLESV2_LIB})
    endif()
    if(EGL_LIB_FOR_WASMCART)
        target_link_libraries(wasmcart PUBLIC ${EGL_LIB_FOR_WASMCART})
    endif()
endif()

# ─── wasmcart-run (standalone player) ───────────────────────────────────

# macOS: no build-tree LC_RPATH (a Homebrew or deps/ directory) in the binary
# that ships. Everything it loads is a system library or an @executable_path
# name of a file in the archive (scripts/check-portable.mjs checks).
if(APPLE)
    set(CMAKE_SKIP_BUILD_RPATH ON)
endif()

if(APPLE)
    # mac_layer.m: NSWindow->CALayer resolution + CAMetalLayer vsync/scale
    # for ANGLE's Metal backend (see src/mac_layer.h).
    add_executable(wasmcart-run src/main.c src/egl_context.c src/mac_layer.m)
    target_link_libraries(wasmcart-run PUBLIC "-framework Cocoa" "-framework QuartzCore")
else()
    # src/glibc_compat.c: glibc 2.38 symbols libnode.a needs, for a player
    # linked against an older glibc (empty otherwise)
    add_executable(wasmcart-run src/main.c src/egl_context.c src/glibc_compat.c)
endif()
target_link_libraries(wasmcart-run PRIVATE wasmcart)
# Windows: a GUI-subsystem program, so no console window opens beside the game
# (SDL2main.lib supplies WinMain; src/main.c windows_console() still sends
# the log to a redirect, the console it was started from, or --console)
if(WIN32)
    set_target_properties(wasmcart-run PROPERTIES WIN32_EXECUTABLE ON)
endif()

# Linux: libstdc++ and libgcc linked in, so the player needs no C++ runtime
# from the system (the release is built on glibc 2.34 with a newer GCC than
# that system has). Only N-API and libuv are exported (below), so these
# copies stay private to the executable.
option(WASMCART_STATIC_RUNTIME "Linux: link libstdc++ and libgcc statically" OFF)
if(WASMCART_STATIC_RUNTIME AND UNIX AND NOT APPLE)
    target_link_options(wasmcart-run PRIVATE -static-libstdc++ -static-libgcc)
endif()

# SDL2 — prefer static linking for single-binary distribution
set(SDL2_DIR "" CACHE PATH "Path to SDL2 (Windows)")
# Linux and macOS releases: SDL2 built from source as a static library and
# installed here (lib/libSDL2.a, include/SDL2, bin/sdl2-config). Linked with
# what its own sdl2-config --static-libs lists: on Linux SDL opens X11,
# Wayland, ALSA, PulseAudio, libdecor and udev at run time, so none of them is
# a link dependency of the player; on macOS only system frameworks.
set(SDL2_STATIC_PREFIX "" CACHE PATH "Static SDL2 install prefix (Linux, macOS)")
if(WIN32 AND SDL2_DIR)
    # SDL's VC layout: lib/x64 (its release zip) or lib/arm64 (built in CI).
    if(CMAKE_C_COMPILER_ARCHITECTURE_ID MATCHES "ARM64")
        set(SDL2_ARCH arm64)
    else()
        set(SDL2_ARCH x64)
    endif()
    target_include_directories(wasmcart-run PRIVATE ${SDL2_DIR}/include)
    target_link_libraries(wasmcart-run PRIVATE ${SDL2_DIR}/lib/${SDL2_ARCH}/SDL2.lib ${SDL2_DIR}/lib/${SDL2_ARCH}/SDL2main.lib)
    set(SDL2_HANDLED TRUE)
elseif(SDL2_STATIC_PREFIX AND NOT WIN32)
    set(SDL2_STATIC "${SDL2_STATIC_PREFIX}/lib/libSDL2.a")
    if(NOT EXISTS "${SDL2_STATIC}" OR NOT EXISTS "${SDL2_STATIC_PREFIX}/bin/sdl2-config")
        message(FATAL_ERROR "SDL2_STATIC_PREFIX (${SDL2_STATIC_PREFIX}) has no lib/libSDL2.a or bin/sdl2-config")
    endif()
    execute_process(COMMAND sh "${SDL2_STATIC_PREFIX}/bin/sdl2-config" --static-libs
        OUTPUT_VARIABLE _sdl2_libs OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _sdl2_rc)
    if(NOT _sdl2_rc EQUAL 0)
        message(FATAL_ERROR "sdl2-config --static-libs failed")
    endif()
    separate_arguments(_sdl2_libs UNIX_COMMAND "${_sdl2_libs}")
    # the archive by path, not -L/-lSDL2 (a libSDL2.dylib or .so beside it, or
    # a system one, must never be picked instead)
    list(FILTER _sdl2_libs EXCLUDE REGEX "^-L|^-Wl,-rpath|^-lSDL2$|^-lSDL2main$")
    target_include_directories(wasmcart-run PRIVATE "${SDL2_STATIC_PREFIX}/include")
    target_link_libraries(wasmcart-run PRIVATE "${SDL2_STATIC}" ${_sdl2_libs})
    set(SDL2_HANDLED TRUE)
elseif(NOT WIN32)
    find_library(SDL2_STATIC libSDL2.a PATHS
        /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu /usr/local/lib
        /opt/homebrew/lib /usr/local/opt/sdl2/lib)
endif()
if(SDL2_STATIC AND NOT SDL2_HANDLED)
    message(STATUS "Using static SDL2: ${SDL2_STATIC}")
    target_link_libraries(wasmcart-run PRIVATE ${SDL2_STATIC})
    # Platform-specific SDL2 system deps
    if(APPLE)
        target_link_libraries(wasmcart-run PRIVATE
            "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreHaptics"
            "-framework GameController" "-framework CoreVideo" "-framework Cocoa"
            "-framework IOKit" "-framework ForceFeedback" "-framework Carbon"
            "-framework CoreFoundation" "-framework Metal" "-framework QuartzCore"
            "-framework Security" "-framework SystemConfiguration"
            iconv)
    elseif(WIN32)
        target_link_libraries(wasmcart-run PRIVATE
            winmm imm32 setupapi version ole32 oleaut32 gdi32 user32 shell32 advapi32)
    else()
        target_link_libraries(wasmcart-run PRIVATE
            asound pulse samplerate
            X11 Xext Xcursor Xi Xfixes Xrandr Xss
            wayland-client wayland-egl wayland-cursor
            xkbcommon decor-0
            drm gbm)
    endif()
elseif(NOT SDL2_HANDLED)
    # Fallback to shared SDL2
    find_package(PkgConfig)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(SDL2 sdl2)
        if(SDL2_FOUND)
            target_include_directories(wasmcart-run PRIVATE ${SDL2_INCLUDE_DIRS})
            # Drop SDL2main: sdl2.pc still advertises it, but Homebrew's arm64
            # SDL2 ships no libSDL2main, so the link fails with
            # "ld: library 'SDL2main' not found". It is a WinMain shim we do not
            # need -- src/main.c defines a plain main() and SDL_MAIN_HANDLED is
            # the norm on unix. Windows links SDL2main.lib explicitly above.
            set(SDL2_LINK_LIBS "")
            foreach(_lib ${SDL2_LIBRARIES})
                if(NOT _lib STREQUAL "SDL2main")
                    list(APPEND SDL2_LINK_LIBS ${_lib})
                endif()
            endforeach()
            # pkg_check_modules gives library NAMES; without the matching -L
            # the linker cannot find them. On arm64 macOS Homebrew lives in
            # /opt/homebrew, not /usr/local, so omitting this failed with
            # "ld: library 'SDL2' not found".
            target_link_directories(wasmcart-run PRIVATE ${SDL2_LIBRARY_DIRS})
            target_link_libraries(wasmcart-run PRIVATE ${SDL2_LINK_LIBS})
        endif()
    endif()
endif()

# SDL2 headers (needed regardless of static/shared)
if(NOT SDL2_STATIC_PREFIX)
    find_path(SDL2_INCLUDE SDL2/SDL.h)
endif()
if(SDL2_INCLUDE)
    target_include_directories(wasmcart-run PRIVATE ${SDL2_INCLUDE})
endif()

# EGL
find_library(EGL_LIB EGL)
if(EGL_LIB)
    target_link_libraries(wasmcart-run PRIVATE ${EGL_LIB})
endif()

# ─── WebGPU (SPEC.md, "WebGPU") ─────────────────────────────────────────
#
# WebGPU carts run on the reference host's JavaScript (wasmcart's src/wgpu)
# and Dawn's Node addon (native-dawn), loaded at runtime from a `wgpu/`
# directory beside the executable. Without both paths the build has no
# WebGPU: WebGPU-only carts are refused with that reason, carts that also
# import GL run on GL.
#
#   -DWASMCART_WGPU_JS_DIR=<wasmcart checkout>/src/wgpu
#   -DNATIVE_DAWN_DIR=<native-dawn>/dist/<platform>-<arch>
set(WASMCART_WGPU_JS_DIR "" CACHE PATH "wasmcart's src/wgpu directory (host.js and the generated glue)")
set(NATIVE_DAWN_DIR "" CACHE PATH "native-dawn install prefix for this platform")
# One path without the other used to configure a player with no WebGPU and no
# word about it.
if(WASMCART_WGPU_JS_DIR AND NOT NATIVE_DAWN_DIR)
    message(FATAL_ERROR "WebGPU: WASMCART_WGPU_JS_DIR is set but NATIVE_DAWN_DIR is not. Set both, or neither for a player without WebGPU")
elseif(NATIVE_DAWN_DIR AND NOT WASMCART_WGPU_JS_DIR)
    message(FATAL_ERROR "WebGPU: NATIVE_DAWN_DIR is set but WASMCART_WGPU_JS_DIR is not. Set both, or neither for a player without WebGPU")
endif()
if(WASMCART_WGPU_JS_DIR AND NATIVE_DAWN_DIR)
    if(NOT EXISTS "${WASMCART_WGPU_JS_DIR}/host.js")
        message(FATAL_ERROR "WebGPU: no host.js in WASMCART_WGPU_JS_DIR (${WASMCART_WGPU_JS_DIR}); it must be a wasmcart checkout's src/wgpu")
    endif()
    # the hot imports call Dawn's C API (src/wgpu_imports.cpp): its headers
    # here, its library resolved at run time from wgpu/
    target_include_directories(wasmcart PRIVATE "${NATIVE_DAWN_DIR}/include")
    target_compile_definitions(wasmcart PRIVATE WASMCART_WGPU_NATIVE)
    set(WGPU_OUT "$<TARGET_FILE_DIR:wasmcart-run>/wgpu")
    file(WRITE "${CMAKE_BINARY_DIR}/wgpu-package.json" "{ \"type\": \"module\" }\n")
    # wasmcart's JS keeps its own layout (src/wgpu/ beside src/cartMemory.js,
    # which host.js imports as ../cartMemory.js); wasmcart before 0.32 has no
    # cartMemory.js.
    # native-dawn's layout (its paths.js): dawn.node beside Dawn's library,
    # in bin/ on Windows (with the DXC DLLs Dawn loads) and lib/ elsewhere.
    if(WIN32)
        set(WGPU_DAWN_FILES "${NATIVE_DAWN_DIR}/bin/dawn.node" "${NATIVE_DAWN_DIR}/bin/webgpu_dawn.dll"
            "${NATIVE_DAWN_DIR}/bin/dxcompiler.dll" "${NATIVE_DAWN_DIR}/bin/dxil.dll")
        # Dawn's DLLs use the dynamic Visual C++ runtime (this program links
        # it statically). Ship it beside them so WebGPU works without the VC++
        # redistributable installed: Node loads an addon with
        # LOAD_WITH_ALTERED_SEARCH_PATH, so its DLLs come from wgpu/.
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
        include(InstallRequiredSystemLibraries)
        foreach(_dll msvcp140 msvcp140_atomic_wait vcruntime140 vcruntime140_1)
            set(_found "")
            foreach(_lib ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})
                get_filename_component(_name "${_lib}" NAME_WE)
                string(TOLOWER "${_name}" _name)
                if(_name STREQUAL _dll)
                    set(_found "${_lib}")
                endif()
            endforeach()
            if(NOT _found)
                message(FATAL_ERROR "WebGPU: no ${_dll}.dll in the Visual C++ redistributable (${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})")
            endif()
            list(APPEND WGPU_DAWN_FILES "${_found}")
        endforeach()
    elseif(APPLE)
        set(WGPU_DAWN_FILES "${NATIVE_DAWN_DIR}/lib/dawn.node" "${NATIVE_DAWN_DIR}/lib/libwebgpu_dawn.dylib")
    else()
        set(WGPU_DAWN_FILES "${NATIVE_DAWN_DIR}/lib/dawn.node" "${NATIVE_DAWN_DIR}/lib/libwebgpu_dawn.so")
    endif()
    foreach(_f ${WGPU_DAWN_FILES})
        if(NOT EXISTS "${_f}")
            message(FATAL_ERROR "WebGPU: ${_f} is missing (NATIVE_DAWN_DIR must be native-dawn's dist/<platform>-<arch>)")
        endif()
    endforeach()
    # A target of its own, run on every build: as a POST_BUILD step it only ran
    # when the executable relinked, so edited JS was silently left stale.
    add_custom_target(wasmcart-wgpu ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${WGPU_OUT}/src/wgpu"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/src/wgpu_bridge.cjs"
            ${WGPU_DAWN_FILES}
            "${WGPU_OUT}/"
        # every script in wasmcart's src/wgpu, and a failed build when one of
        # them imports a file that is not there (scripts/wgpu-js.cmake)
        COMMAND ${CMAKE_COMMAND} "-DSRC=${WASMCART_WGPU_JS_DIR}" "-DOUT=${WGPU_OUT}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/scripts/wgpu-js.cmake"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/wgpu-package.json" "${WGPU_OUT}/package.json"
        COMMENT "WebGPU support -> wgpu/")
    add_dependencies(wasmcart-wgpu wasmcart-run)
endif()

# Native addons (dawn.node above) resolve N-API and libuv from the process
# that loads them. libnode is linked statically, so its symbols are inside
# this executable but not exported until listed here. A macOS executable
# exports its global symbols already (dawn.node finds them through
# -undefined dynamic_lookup), so strip it with `strip -x`, which keeps them.
# Windows: libnode's N-API objects declare every napi_* function
# __declspec(dllexport), so this executable exports them as node.exe does.
# dawn.node (native-dawn 0.1.2+) delay-loads them from "node.exe", which its
# delay-load hook maps to the program loading it; test/wgpu_exports.mjs checks
# that each one it needs is exported.
if(UNIX AND NOT APPLE)
    file(WRITE "${CMAKE_BINARY_DIR}/node-api-exports.list" "{ napi_*; node_api_*; uv_*; };\n")
    target_link_options(wasmcart-run PRIVATE "-Wl,--dynamic-list=${CMAKE_BINARY_DIR}/node-api-exports.list")
endif()

# macOS: ANGLE's prebuilt dylibs name themselves ./libEGL.dylib and
# ./libGLESv2.dylib, so the player only started when run from its own
# directory. Point it at the copies beside the executable instead, and re-sign
# (changing a load command invalidates the ad-hoc signature, and Apple Silicon
# refuses to run an unsigned binary).
if(APPLE AND ANGLE_DIR)
    add_custom_command(TARGET wasmcart-run POST_BUILD
        COMMAND install_name_tool
            -change ./libEGL.dylib @executable_path/libEGL.dylib
            -change ./libGLESv2.dylib @executable_path/libGLESv2.dylib
            $<TARGET_FILE:wasmcart-run>
        COMMAND codesign --force --sign - $<TARGET_FILE:wasmcart-run>
        VERBATIM)
endif()

# ─── Status ─────────────────────────────────────────────────────────────

message(STATUS "")
message(STATUS "wasmcart-native:")
message(STATUS "  libnode: ${LIBNODE_DIR}")
message(STATUS "  SDL2:    ${SDL2_STATIC}")
message(STATUS "  EGL:     ${EGL_LIB}")
message(STATUS "  GLESv2:  ${GLESV2_LIB}")
if(WASMCART_WGPU_JS_DIR AND NATIVE_DAWN_DIR)
    message(STATUS "  WebGPU:  yes (${WASMCART_WGPU_JS_DIR}, ${NATIVE_DAWN_DIR})")
else()
    message(STATUS "  WebGPU:  NO (WASMCART_WGPU_JS_DIR and NATIVE_DAWN_DIR are not set): WebGPU carts are refused, dual carts run on GL")
endif()
message(STATUS "")
