# Copyright (c) Meta Platforms, Inc. and affiliates.
#
# This source code is licensed under the MIT license found in the
# LICENSE file in the root directory of this source tree.

# loom-core: the Loom renderer core plus the headless host, built with plain
# CMake on a desktop machine. It contains no iOS or Android code: the React
# Native libraries are built from the materialized react-native tree
# (`loom materialize`, which carries Loom's overrides) through their own
# CMakeLists, which already select `platform/cxx` when ANDROID is not set.
#
#   cmake -S packages/react-native-loom/hosts/headless -B build/loom-core \
#         -DLOOM_REACT_NATIVE_DIR=<app>/node_modules/.loom/react-native
#   cmake --build build/loom-core --target loom-core-tests loom-core-headless-tests
#   ctest --test-dir build/loom-core
#
# Third-party libraries are fetched at the versions React Native pins; pass
# -DLOOM_USE_SYSTEM_DEPS=ON to use system packages instead.

cmake_minimum_required(VERSION 3.19)
project(loom-core LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(LOOM_REACT_NATIVE_DIR "" CACHE PATH "The materialized react-native tree")
if(NOT LOOM_REACT_NATIVE_DIR)
  set(LOOM_REACT_NATIVE_DIR
      "${CMAKE_CURRENT_LIST_DIR}/../../../../apps/loom-test-app/node_modules/.loom/react-native")
endif()
file(REAL_PATH "${LOOM_REACT_NATIVE_DIR}" LOOM_REACT_NATIVE_DIR)
if(NOT EXISTS "${LOOM_REACT_NATIVE_DIR}/ReactCommon/react/renderer/loom/host/LoomHost.h")
  message(FATAL_ERROR
      "LOOM_REACT_NATIVE_DIR=${LOOM_REACT_NATIVE_DIR} is not a materialized Loom tree "
      "(loom/host/LoomHost.h is missing). Run `loom materialize` first.")
endif()

# The switches the Loom sources branch on (see cmake-utils/react-native-flags.cmake).
# The core runs its worker. Where JavaScript runs is a runtime setting
# (LoomJavaScriptThread), so the same binaries serve both modes; the tests run once per mode.
set(LOOM_RENDERER ON CACHE BOOL "")
set(LOOM_WORKER ON CACHE BOOL "")
set(LOOM_PROFILE OFF CACHE BOOL "")

# Counters and a mode reset that only tests see (LoomJavaScriptThread.h).
add_compile_definitions(LOOM_TEST_HOOKS=1)

# Sanitizers and fuzzing (scripts/fuzz-cpp.sh): LOOM_SANITIZE is a -fsanitize list, LOOM_FUZZ adds the libFuzzer targets.
set(LOOM_SANITIZE "" CACHE STRING "-fsanitize list, e.g. address,undefined or thread")
option(LOOM_FUZZ "Build the libFuzzer targets" OFF)
if(LOOM_SANITIZE)
  # Homebrew LLVM's libc++ no longer pulls <cstdlib> in transitively; some React Native headers rely on it.
  add_compile_options(-fsanitize=${LOOM_SANITIZE} -fno-omit-frame-pointer -g "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-include cstdlib>")
  add_link_options(-fsanitize=${LOOM_SANITIZE})
  if(LOOM_FUZZ)
    add_compile_options(-fsanitize=fuzzer-no-link)
  endif()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # The core's static libraries reference each other in both directions; lld resolves them in any order, as
  # Apple's linker does. 16-byte atomics (the feature flags accessor) come from libatomic.
  add_link_options(-fuse-ld=lld)
  link_libraries(atomic)
endif()

set(REACT_COMMON_DIR "${LOOM_REACT_NATIVE_DIR}/ReactCommon")
set(REACT_ANDROID_DIR "${LOOM_REACT_NATIVE_DIR}/ReactAndroid")
set(REACT_NATIVE_DEBUG_OPTIMIZED OFF)

# Third-party dependencies at React Native's pinned versions (see
# cmake/LoomThirdParty.cmake).
include("${CMAKE_CURRENT_LIST_DIR}/cmake/LoomThirdParty.cmake")

# The React Native libraries the core links, in-tree. Closure of
# react_renderer_uimanager, react_renderer_componentregistry, rrc_view,
# rrc_root and the other targets the Android test executable names.
set(LOOM_RN_SUBDIRS
    callinvoker
    cxxreact
    jserrorhandler
    jsi
    jsinspector-modern
    jsinspector-modern/cdp
    jsinspector-modern/network
    jsinspector-modern/tracing
    logger
    oscompat
    react/bridging
    react/cxxstableapi
    react/debug
    react/featureflags
    react/nativemodule/core
    react/performance/timeline
    react/renderer/attributedstring
    react/renderer/bridging
    react/renderer/componentregistry
    react/renderer/components/legacyviewmanagerinterop
    react/renderer/components/root
    react/renderer/components/scrollview
    react/renderer/components/text
    react/renderer/components/view
    react/renderer/consistency
    react/renderer/core
    react/renderer/element
    react/renderer/css
    react/renderer/debug
    react/renderer/dom
    react/renderer/graphics
    react/renderer/leakchecker
    react/renderer/mapbuffer
    react/renderer/mounting
    react/renderer/runtimescheduler
    react/renderer/telemetry
    react/renderer/textlayoutmanager
    react/renderer/uimanager
    react/renderer/uimanager/consistency
    react/renderer/loom
    react/timing
    react/utils
    reactperflogger
    runtimeexecutor)

include("${REACT_COMMON_DIR}/cmake-utils/react-native-flags.cmake")
# Some RN CMakeLists call it without including it (Android loads it globally).
include("${REACT_COMMON_DIR}/cmake-utils/internal/react-native-platform-selector.cmake")

foreach(subdir IN LISTS LOOM_RN_SUBDIRS)
  add_subdirectory("${REACT_COMMON_DIR}/${subdir}" "ReactCommon/${subdir}")
endforeach()

# Yoga builds `yogacore`; the React Native CMakeLists link it as `yoga`.
add_subdirectory("${REACT_COMMON_DIR}/yoga" "ReactCommon/yoga")
add_library(yoga ALIAS yogacore)
target_compile_definitions(yogacore PRIVATE LOOM_YOGA_COUNTERS LOOM_YOGA_VERIFY_SKIP)

# Most React Native libraries are OBJECT libraries that the Android build
# merges into one shared library; do the same into one static library.
set(LOOM_CORE_OBJECTS "")
set(LOOM_CORE_LIBRARIES "")
set(LOOM_CORE_INCLUDES "")
foreach(subdir IN LISTS LOOM_RN_SUBDIRS)
  get_property(targets DIRECTORY "${REACT_COMMON_DIR}/${subdir}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(target IN LISTS targets)
    get_target_property(type ${target} TYPE)
    # OBJECT libraries propagate nothing by linking; take their include
    # directories (including the platform/cxx ones) directly.
    list(APPEND LOOM_CORE_INCLUDES "$<TARGET_PROPERTY:${target},INTERFACE_INCLUDE_DIRECTORIES>")
    if(type STREQUAL "OBJECT_LIBRARY")
      list(APPEND LOOM_CORE_OBJECTS $<TARGET_OBJECTS:${target}>)
    elseif(type STREQUAL "STATIC_LIBRARY" OR type STREQUAL "SHARED_LIBRARY")
      list(APPEND LOOM_CORE_LIBRARIES ${target})
    endif()
  endforeach()
endforeach()

add_library(loom-core STATIC
    LoomHeadlessHost.cpp
    # The library API's animation lane converts AnimatedProps (react/loom/Loom.h, LoomApi.cpp). Only the
    # conversion and the serializer: the rest of animationbackend needs the platform's codegen'd
    # components.
    "${REACT_COMMON_DIR}/react/renderer/animationbackend/LoomAnimatedProps.cpp"
    "${REACT_COMMON_DIR}/react/renderer/animationbackend/AnimatedPropSerializer.cpp"
    ${LOOM_CORE_OBJECTS})
target_include_directories(loom-core PUBLIC
    "${REACT_COMMON_DIR}"
    "${CMAKE_CURRENT_LIST_DIR}"
    ${LOOM_CORE_INCLUDES})
target_link_libraries(loom-core
    PUBLIC
      ${LOOM_CORE_LIBRARIES}
      yogacore
      folly_runtime
      glog
      boost
      fast_float)
target_compile_reactnative_options(loom-core PRIVATE)

# Tests. The renderer and worker suites are the ones the Android build runs;
# they drive the core through TestUIManagerDelegate. The headless suite drives
# it through LoomHeadlessHost.
enable_testing()

add_executable(loom-core-tests
    "${REACT_COMMON_DIR}/react/renderer/loom/tests/LoomRendererTest.cpp"
    "${REACT_COMMON_DIR}/react/renderer/loom/tests/LoomWorkerTest.cpp"
    "${REACT_COMMON_DIR}/react/renderer/loom/tests/LoomPropsTest.cpp"
    "${REACT_COMMON_DIR}/react/renderer/loom/tests/LoomApiConformanceTest.cpp"
    "${REACT_COMMON_DIR}/react/renderer/loom/tests/LoomEventManagerTest.cpp"
    "${REACT_COMMON_DIR}/react/renderer/loom/tests/LoomLibrariesTest.cpp")
# Replays the JS renderer's commit buffers through the reader on a real Hermes runtime. LOOM_HERMES_DIR is a hermes-engine
# destroot (its include/ and Library/Frameworks/macosx/hermesvm.framework); LOOM_REPLAY_DIR, at run time, the fuzzer's dump.
set(LOOM_HERMES_DIR "" CACHE PATH "A hermes-engine destroot, for the commit replay test")
if(LOOM_HERMES_DIR)
  add_executable(loom-commit-replay-tests tests/LoomCommitReplayTest.cpp)
  target_compile_reactnative_options(loom-commit-replay-tests PRIVATE)
  target_include_directories(loom-commit-replay-tests PRIVATE "${LOOM_HERMES_DIR}/include" "${LOOM_HERMES_DIR}/include/hermes")
  target_link_libraries(loom-commit-replay-tests PRIVATE loom-core GTest::gtest_main
      "${LOOM_HERMES_DIR}/Library/Frameworks/macosx/hermesvm.framework/hermesvm")
endif()

# The packages of the repository, next to react-native-loom: their C++ and their tests.
set(LOOM_PACKAGES_DIR "${CMAKE_CURRENT_LIST_DIR}/../../.." CACHE PATH "The folder of the list and paint packages")
foreach(package list paint)
  set(package_loom "${LOOM_PACKAGES_DIR}/${package}/src/ReactCommon/react/renderer/loom")
  file(GLOB package_sources CONFIGURE_DEPENDS "${package_loom}/${package}/*.cpp")
  target_sources(loom-core-tests PRIVATE ${package_sources})
  target_include_directories(loom-core-tests PRIVATE "${LOOM_PACKAGES_DIR}/${package}/src/ReactCommon")
endforeach()
target_sources(loom-core-tests PRIVATE
    "${LOOM_PACKAGES_DIR}/list/src/ReactCommon/react/renderer/loom/tests/LoomListControllerTest.cpp"
    "${LOOM_PACKAGES_DIR}/paint/src/ReactCommon/react/renderer/loom/tests/LoomPaintTest.cpp"
    "${REACT_COMMON_DIR}/react/renderer/loom/tests/LoomSnapshotTest.cpp")
target_compile_reactnative_options(loom-core-tests PRIVATE)
target_link_libraries(loom-core-tests PRIVATE loom-core GTest::gtest_main $<$<PLATFORM_ID:Darwin>:-Wl,-framework,CoreFoundation>)
# Every suite runs once per mode: JavaScript on the UI thread (main) and on its own thread
# (background); LOOM_TEST_JS_THREAD selects it (see LoomTestMode.h).
foreach(mode main background)
  add_test(NAME loom-core-tests-${mode} COMMAND loom-core-tests)
  set_tests_properties(loom-core-tests-${mode} PROPERTIES ENVIRONMENT LOOM_TEST_JS_THREAD=${mode})
endforeach()

add_executable(loom-oracle-tests tests/LoomLayoutOracleTest.cpp)
target_compile_reactnative_options(loom-oracle-tests PRIVATE)
target_link_libraries(loom-oracle-tests PRIVATE loom-core GTest::gtest_main)
foreach(mode main background)
  add_test(NAME loom-oracle-tests-${mode} COMMAND loom-oracle-tests)
  set_tests_properties(loom-oracle-tests-${mode} PROPERTIES ENVIRONMENT LOOM_TEST_JS_THREAD=${mode})
endforeach()
# The settings the platforms ship with (early creates, parallel text...), which the runs above leave at their neutral defaults.
foreach(platform ios android)
  add_test(NAME loom-oracle-tests-${platform} COMMAND loom-oracle-tests)
  set_tests_properties(loom-oracle-tests-${platform} PROPERTIES ENVIRONMENT "LOOM_TEST_JS_THREAD=background;LOOM_TEST_PLATFORM=${platform}")
endforeach()
# The densities of real devices: layout rounds to the pixel grid at each.
foreach(scale 2.625 2.75 3)
  add_test(NAME loom-oracle-tests-scale-${scale} COMMAND loom-oracle-tests)
  set_tests_properties(loom-oracle-tests-scale-${scale} PROPERTIES ENVIRONMENT "LOOM_TEST_JS_THREAD=background;LOOM_ORACLE_SCALE=${scale}")
endforeach()

add_executable(loom-core-headless-tests
    tests/LoomHeadlessHostTest.cpp
    tests/LoomHeadlessBindingTest.cpp
    tests/LoomAllocationCounter.cpp
    tests/LoomSettingsTest.cpp
    tests/LoomModeTest.cpp
    tests/LoomFlatteningParityTest.cpp
    tests/LoomHostEntryPointsTest.cpp
    tests/LoomTemplatePropsTest.cpp)
target_compile_reactnative_options(loom-core-headless-tests PRIVATE)
target_link_libraries(loom-core-headless-tests PRIVATE loom-core GTest::gtest_main)
foreach(mode main background)
  add_test(NAME loom-core-headless-tests-${mode} COMMAND loom-core-headless-tests)
  set_tests_properties(loom-core-headless-tests-${mode} PROPERTIES ENVIRONMENT LOOM_TEST_JS_THREAD=${mode})
endforeach()

# A platform with view rules of its own: its HostPlatformViewTraitsInitializer comes before the cxx one, for the
# test and for the classification, which is compiled into the test in place of the core's.
add_executable(loom-platform-tests
    tests/LoomPlatformTraitsTest.cpp
    "${REACT_COMMON_DIR}/react/renderer/loom/core/LoomRendererProps.cpp")
target_include_directories(loom-platform-tests BEFORE PRIVATE tests/platform)
target_compile_reactnative_options(loom-platform-tests PRIVATE)
target_link_libraries(loom-platform-tests PRIVATE loom-core GTest::gtest_main)
add_test(NAME loom-platform-tests COMMAND loom-platform-tests)

# The LoomList core is platform-free (no React Native, no Yoga): its tests build from the core alone.
set(LOOM_LIST_DIR "${LOOM_PACKAGES_DIR}/list/src/ReactCommon")
add_executable(loom-list-tests
    "${LOOM_LIST_DIR}/react/renderer/loom/list/LoomListCore.cpp"
    "${LOOM_LIST_DIR}/react/renderer/loom/tests/LoomListCoreTest.cpp")
target_include_directories(loom-list-tests PRIVATE "${LOOM_LIST_DIR}" "${REACT_COMMON_DIR}")
target_link_libraries(loom-list-tests PRIVATE GTest::gtest_main)
add_test(NAME loom-list-tests COMMAND loom-list-tests)

if(LOOM_FUZZ)
  add_executable(loom-layout-fuzz tests/LoomLayoutFuzz.cpp)
  target_compile_reactnative_options(loom-layout-fuzz PRIVATE)
  target_link_libraries(loom-layout-fuzz PRIVATE loom-core)
  target_link_options(loom-layout-fuzz PRIVATE -fsanitize=fuzzer)
  add_executable(loom-renderer-fuzz tests/LoomRendererFuzz.cpp)
  target_compile_reactnative_options(loom-renderer-fuzz PRIVATE)
  target_link_libraries(loom-renderer-fuzz PRIVATE loom-core)
  target_link_options(loom-renderer-fuzz PRIVATE -fsanitize=fuzzer)
endif()
