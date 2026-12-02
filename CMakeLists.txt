cmake_minimum_required(VERSION 3.25)
project(tlou-coop LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
# Release by default: old releases accidentally shipped as Debug and cost the friend 40 fps.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(FetchContent)
set(SAFETYHOOK_FETCH_ZYDIS ON)
FetchContent_Declare(safetyhook
    GIT_REPOSITORY https://github.com/cursey/safetyhook
    GIT_TAG        629558c64009a7291ba6ed5cfb49187086a27a47)
FetchContent_MakeAvailable(safetyhook)

get_filename_component(LLVM_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
find_program(CMAKE_ASM_MASM_COMPILER NAMES llvm-ml64 ml64 HINTS "${LLVM_BIN}" REQUIRED)
enable_language(ASM_MASM)

# Code that does not touch the game: built into the mod and into the tests.
add_library(core STATIC src/log.cpp src/config.cpp src/net/link.cpp src/net/steam.cpp src/net/protocol.cpp src/update/signing.cpp)
target_include_directories(core PUBLIC src)
target_compile_options(core PRIVATE /W4 /utf-8)
target_link_libraries(core PUBLIC ws2_32 bcrypt)

add_library(winmm-thunks OBJECT src/proxy/winmm_thunks.asm)
add_library(tlou-coop SHARED
    src/main.cpp
    src/proxy/winmm_proxy.cpp src/proxy/winmm_exports.def
    src/game/engine.cpp src/game/spawners.cpp
    src/coop/state.cpp src/coop/partner.cpp src/coop/enemies.cpp src/coop/objects.cpp src/coop/probe.cpp src/coop/mirror.cpp src/coop/story.cpp src/coop/session.cpp
    src/ui/menu.cpp src/ui/clipboard.cpp src/update/update.cpp)
target_compile_options(tlou-coop PRIVATE /W4 /utf-8)
target_link_libraries(tlou-coop PRIVATE core winmm-thunks safetyhook winhttp)
set_target_properties(tlou-coop PROPERTIES OUTPUT_NAME winmm PREFIX "")

add_executable(unittest tests/unittest.cpp)
target_link_libraries(unittest PRIVATE core)
target_compile_options(unittest PRIVATE /W4 /utf-8)

add_executable(netsim tests/netsim.cpp)
target_link_libraries(netsim PRIVATE core)
target_compile_options(netsim PRIVATE /W4 /utf-8)

add_executable(signer tools/signer.cpp)
target_link_libraries(signer PRIVATE core)
target_compile_options(signer PRIVATE /W4 /utf-8)
