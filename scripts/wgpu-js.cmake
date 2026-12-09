# The WebGPU host's JavaScript into a build's wgpu/ directory:
#
#   cmake -DSRC=<wasmcart>/src/wgpu -DOUT=<build>/wgpu -P scripts/wgpu-js.cmake
#
# Every .js and .mjs in SRC goes to OUT/src/wgpu/ (wasmcart's own layout), and
# SRC/../cartMemory.js to OUT/src/ when there is one (wasmcart 0.32 and
# later). A script that is no longer in SRC is removed from OUT/src/wgpu/.
# Then every relative import in the copied files must name a file that is
# there, or this fails and names it: a player whose wgpu/ lacks a file host.js
# imports cannot load WebGPU, and runs a cart that also has GL on GL instead.
# (The list used to be written out in CMakeLists.txt; host.js gained an import,
# the list did not, and builds went on succeeding.) test/wgpu_js_test.sh.
if(NOT SRC OR NOT OUT)
    message(FATAL_ERROR "wgpu-js.cmake: pass -DSRC=<wasmcart>/src/wgpu and -DOUT=<build>/wgpu")
endif()
if(NOT EXISTS "${SRC}/host.js")
    message(FATAL_ERROR "WebGPU: no host.js in ${SRC} (WASMCART_WGPU_JS_DIR must be a wasmcart checkout's src/wgpu)")
endif()

# Script mode (-P) starts every policy at OLD on CMake 3 (IN_LIST is CMP0057); set them as the build does.
cmake_minimum_required(VERSION 3.16)

function(wgpu_copy from to_dir)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${from}" "${to_dir}/" RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "WebGPU: could not copy ${from} to ${to_dir}")
    endif()
endfunction()

file(MAKE_DIRECTORY "${OUT}/src/wgpu")
file(GLOB sources "${SRC}/*.js" "${SRC}/*.mjs")
set(names "")
foreach(f ${sources})
    get_filename_component(name "${f}" NAME)
    list(APPEND names "${name}")
    wgpu_copy("${f}" "${OUT}/src/wgpu")
endforeach()
file(GLOB have "${OUT}/src/wgpu/*.js" "${OUT}/src/wgpu/*.mjs")
foreach(f ${have})
    get_filename_component(name "${f}" NAME)
    if(NOT name IN_LIST names)
        file(REMOVE "${f}")
    endif()
endforeach()
if(EXISTS "${SRC}/../cartMemory.js")
    wgpu_copy("${SRC}/../cartMemory.js" "${OUT}/src")
else()
    file(REMOVE "${OUT}/src/cartMemory.js")
endif()

# import ... from './x.js', import './x.js', import('./x.js'), export ... from './x.js'
set(missing "")
file(GLOB copied "${OUT}/src/wgpu/*.js" "${OUT}/src/wgpu/*.mjs" "${OUT}/src/*.js")
foreach(f ${copied})
    file(READ "${f}" text)
    get_filename_component(dir "${f}" DIRECTORY)
    file(RELATIVE_PATH rel "${OUT}" "${f}")
    string(REGEX MATCHALL "(from|import)[ \t]*\\(?[ \t]*['\"]\\.\\.?/[^'\"\n]+['\"]" found "${text}")
    foreach(m ${found})
        string(REGEX REPLACE "^[^'\"]*['\"]([^'\"]+)['\"]$" "\\1" spec "${m}")
        if(NOT EXISTS "${dir}/${spec}")
            string(APPEND missing "\n  wgpu/${rel} imports ${spec}, which is not in the build")
        endif()
    endforeach()
endforeach()
if(missing)
    message(FATAL_ERROR "WebGPU: the host's JavaScript is incomplete, so this player could not load WebGPU:${missing}\n"
        "Source: ${SRC}. Is WASMCART_WGPU_JS_DIR a whole wasmcart checkout's src/wgpu?")
endif()
