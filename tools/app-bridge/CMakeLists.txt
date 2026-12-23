# Fork-owned file: static target llama-app-bridge, the plain C shim over libcommon the app links through
# llama.framework (build-xcframework-ios.sh). Added from the root CMakeLists.txt when LLAMA_APP_BRIDGE is ON.
# wangqi modified 2026-11-24
set(TARGET llama-app-bridge)
add_library(${TARGET} STATIC llama-app-bridge.cpp llama-app-bridge.h)
target_include_directories(${TARGET} PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR})
# mtmd.h comes from upstream's mtmd target (tools/mtmd, built standalone with LLAMA_BUILD_MTMD); it is defined after
# this directory is added, which CMake resolves at generate time. The root CMakeLists.txt checks that it is built.
# wangqi modified 2026-11-27
target_link_libraries     (${TARGET} PUBLIC  llama-common llama mtmd)
target_compile_features   (${TARGET} PRIVATE cxx_std_17)

# test-spec-bridge: greedy runs through the lab_spec_* API and the selftest of its pure rules; OFF by default, so the
# xcframework build does not change // wangqi modified 2026-12-22
option(LLAMA_APP_BRIDGE_TESTS "llama: build test-spec-bridge (needs LLAMA_APP_BRIDGE)" OFF)
if (LLAMA_APP_BRIDGE_TESTS)
    add_executable(test-spec-bridge test-spec-bridge.cpp)
    target_link_libraries(test-spec-bridge PRIVATE ${TARGET})
    target_compile_features(test-spec-bridge PRIVATE cxx_std_17)
endif()
