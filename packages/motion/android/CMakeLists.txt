cmake_minimum_required(VERSION 3.22)
project(loommotion LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(LOOM_RENDERER ON)
set(REACT_COMMON_DIR "${REACT_NATIVE_DIR}/ReactCommon")
include("${REACT_COMMON_DIR}/cmake-utils/react-native-flags.cmake")
include("${REACT_NATIVE_DIR}/ReactAndroid/cmake-utils/folly-flags.cmake")

find_package(ReactAndroid REQUIRED CONFIG)
find_package(fbjni REQUIRED CONFIG)

set(SRC "${CMAKE_CURRENT_SOURCE_DIR}/../src")
file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${SRC}/ReactCommon/*.cpp")
add_library(loommotion SHARED ${sources} src/main/jni/OnLoad.cpp)
target_include_directories(loommotion PRIVATE "${SRC}/ReactCommon")
target_compile_reactnative_options(loommotion PRIVATE)
target_compile_options(loommotion PRIVATE ${folly_FLAGS} -O2 -fvisibility=hidden -fexceptions -frtti)
target_link_libraries(loommotion ReactAndroid::reactnative ReactAndroid::jsi fbjni::fbjni log)
target_link_options(loommotion PRIVATE -Wl,--gc-sections)
