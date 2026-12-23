# Loom adapter for react-native-reanimated (see ../README.md).
#
# Passed to Reanimated's build as CMAKE_PROJECT_Reanimated_INCLUDE, so it runs
# inside Reanimated's own CMakeLists.txt, right after its project() call. It
# defers itself to the end of that file, when the `reanimated` library exists,
# and puts the adapter's patched/<version>/ files in the place of the originals
# (plus the adapter's own sources), and compiles it against React Native's
# Android graphics headers (see below). Reanimated's CMakeLists.txt is unchanged.
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL loom_reanimated_adapter)

function(loom_reanimated_adapter)
  get_target_property(sources reanimated SOURCES)
  file(GLOB patched "${LOOM_REANIMATED_ADAPTER_DIR}/patched/${LOOM_REANIMATED_VERSION}/*.cpp")
  file(GLOB adapter "${LOOM_REANIMATED_ADAPTER_DIR}/cpp/*.cpp")
  foreach(file ${patched})
    get_filename_component(name "${file}" NAME_WE)
    list(FILTER sources EXCLUDE REGEX "/${name}\\.cpp$")
  endforeach()
  set_property(TARGET reanimated PROPERTY SOURCES ${sources})
  target_sources(reanimated PRIVATE ${patched} ${adapter})
  target_include_directories(reanimated PRIVATE "${LOOM_REANIMATED_ADAPTER_DIR}/cpp")
  # Reanimated 4.8.0 keeps an unused helper (roundTextMetrics in Fabric/updates/AnimatedPropsRegistry.cpp);
  # this NDK's clang treats it as an error under Reanimated's -Werror. Scoped to this target.
  target_compile_options(reanimated PRIVATE -Wno-unneeded-internal-declaration)
  # Reanimated 4.8.0+ changed internal APIs the adapter uses (UpdateValues base/style on Android,
  # overlay tags, const endLayoutAnimation, updateLayoutAnimationTarget's frameProps). See the sources.
  if(LOOM_REANIMATED_VERSION VERSION_GREATER_EQUAL 4.8.0)
    target_compile_definitions(reanimated PRIVATE LOOM_REANIMATED_GE_4_8=1)
  endif()
  # Reanimated 4.9.0+ has one layout-animations proxy class (LoomLayoutAnimationsBase.h).
  if(LOOM_REANIMATED_VERSION VERSION_GREATER_EQUAL 4.9.0)
    target_compile_definitions(reanimated PRIVATE LOOM_REANIMATED_GE_4_9=1)
  endif()

  # Reanimated puts React Native's cxx graphics headers on its include path,
  # ahead of the Android ones libreactnative is built with. Their `Color` is an
  # int32_t; Android's is {int32_t, bool}, so every props field after the first
  # color sits at another offset in libreanimated than in libreactnative (a
  # shared transition reads `boxShadow` from garbage there). Use Android's.
  get_target_property(includes reanimated INCLUDE_DIRECTORIES)
  list(TRANSFORM includes REPLACE "/react/renderer/graphics/platform/cxx$" "/react/renderer/graphics/platform/android")
  set_property(TARGET reanimated PROPERTY INCLUDE_DIRECTORIES ${includes})
endfunction()
