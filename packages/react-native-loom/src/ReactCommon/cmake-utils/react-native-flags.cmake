# Copyright (c) Meta Platforms, Inc. and affiliates.
#
# This source code is licensed under the MIT license found in the
# LICENSE file in the root directory of this source tree.

cmake_minimum_required(VERSION 3.13)
set(CMAKE_VERBOSE_MAKEFILE on)

if(NOT DEFINED LOOM_PROFILE)
    set(LOOM_PROFILE OFF)
endif()
if(NOT DEFINED LOOM_TRACE_SECTIONS)
    set(LOOM_TRACE_SECTIONS OFF)
endif()
# The worker is part of the Loom renderer: on exactly when the renderer is.
if(DEFINED LOOM_RENDERER AND LOOM_RENDERER)
    set(LOOM_WORKER ON)
else()
    set(LOOM_WORKER OFF)
endif()

# This CMake file exposes the React Native Flags that all the libraries should use when
# compiling a module that will end up inside libreactnative.so

SET(reactnative_FLAGS
        -Wall
        -Werror
        -fexceptions
        -frtti
        -std=c++20
        -DFOLLY_NO_CONFIG=1
        -DLOG_TAG=\"ReactNative\"
)

# Loom compile-time switches.
#
# Each is a CMake cache variable supplied by the build (on Android, ReactAndroid's Gradle
# properties of the same name) and is mirrored here as a preprocessor macro of the same name, so
# that code can branch on it with `#if`. They are always defined, as `1` or `0`, rather than only
# defined when set, so that `#if LOOM_RENDERER` is unambiguous and cannot silently take the wrong
# branch under -Wundef.
#
# Where JavaScript runs (UI thread or its own thread) is not a build switch: it is a runtime setting
# fixed at startup (LoomJavaScriptThread.h), so one build serves both.
#
#   LOOM_RENDERER Selects the independent direct JS-host-to-Yoga-to-Android-view renderer.
#                      Legacy Fabric remains on its normal path and synchronization model.
#   LOOM_WORKER Loom's worker thread (commit preparation off the JS thread; mounting stays on
#                      the UI thread). Derived: always equal to LOOM_RENDERER.
#
# All default to 0: without any of them the build is upstream React Native.
function(loom_compile_switch target_name scope name)
  if(${name})
    target_compile_definitions(${target_name} ${scope} ${name}=1)
  else()
    target_compile_definitions(${target_name} ${scope} ${name}=0)
  endif()
endfunction()

# Targets that run while debugging, on an error or once at startup, never while rendering, scrolling or
# handling input. A release build optimises them for size; every other target keeps -O2.
set(LOOM_COLD_TARGETS
        bridgeless
        bridgelesshermes
        bridgelessnativeviewconfig
        hermes_executor
        hermes_executor_common
        hermes_inspector_modern
        hermesinstancejni
        jserrorhandler
        jsijniprofiler
        jsinspector
        jsinspector_cdp
        jsinspector_network
        jsinspector_tracing
        jsireact
        jsitooling
        logger
        mapbufferjni
        react_codegen_rncore
        react_cxxreact
        react_debug
        react_devsupportjni
        react_featureflags
        react_featureflagsjni
        react_nativemodule_defaults
        react_nativemodule_featureflags
        react_nativemodule_idlecallbacks
        react_nativemodule_intersectionobserver
        react_nativemodule_microtasks
        react_nativemodule_mutationobserver
        react_nativemodule_resizeobserver
        react_nativemodule_viewtransition
        react_nativemodule_webperformance
        react_networking
        react_newarchdefaults
        react_performance_cdpmetrics
        react_performance_timeline
        react_renderer_animations
        react_renderer_componentregistry
        react_renderer_css
        react_renderer_debug
        react_renderer_element
        react_renderer_leakchecker
        react_renderer_mapbuffer
        react_renderer_mounting
        react_renderer_observers_events
        react_renderer_observers_intersection
        react_renderer_observers_mutation
        react_renderer_observers_resize
        react_renderer_scheduler
        react_renderer_telemetry
        react_renderer_viewtransition
        react_tracingjni
        reactnativeblob
        reactnativejni
        reactnativejni_common
        reactperflogger
        rninstance
        rrc_legacyviewmanagerinterop
        rrc_modal
        rrc_progressbar
        rrc_safeareaview
        rrc_switch
        rrc_unimplementedview
)

# This function can be used to configure the reactnative flags for a specific target in
# a convenient way. The usage is:
#
# target_compile_reactnative_options(target_name scope)
#
# scope is either PUBLIC, PRIVATE or INTERFACE

function(target_compile_reactnative_options target_name scope)
  target_compile_options(${target_name} ${scope} ${reactnative_FLAGS})
  if(ANDROID AND LOOM_RENDERER AND target_name IN_LIST LOOM_COLD_TARGETS)
    target_compile_options(${target_name} PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Oz>)
  endif()
  # TODO T228344694 improve this so that it works for all platforms
  if(ANDROID)
    target_compile_definitions(${target_name} ${scope} RN_SERIALIZABLE_STATE)
  endif()
  target_compile_definitions(${target_name} ${scope} HERMES_V1_ENABLED=1)

  # The main-thread jank reporter (debug builds only; see JankReporter.h). Compiled in for debug
  # builds in either mode; it only reports while JavaScript runs on the UI thread.
  if(ANDROID)
    target_compile_definitions(${target_name} ${scope} RN_JANK_REPORTER=1)
  endif()
  loom_compile_switch(${target_name} ${scope} LOOM_RENDERER)
  loom_compile_switch(${target_name} ${scope} LOOM_WORKER)
  target_compile_definitions(
          ${target_name} ${scope}
          LOOM_PROFILE=$<BOOL:${LOOM_PROFILE}>
          LOOM_TRACE_SECTIONS=$<BOOL:${LOOM_TRACE_SECTIONS}>
  )
endfunction()
