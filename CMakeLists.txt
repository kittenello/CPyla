cmake_minimum_required(VERSION 3.24)
project(CPyla VERSION 0.1.0 LANGUAGES CXX)
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use MSVC x64")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(PROFILE "core-only" CACHE STRING "core-only, flask, native-web")
set(D "${CMAKE_SOURCE_DIR}/build/deps")
set(FF "${D}/ffmpeg-N-131011-gd65878e7c9-win64-lgpl-shared")
set(CV "${D}/opencv/build")
add_compile_options(/utf-8 /bigobj /EHsc /MP4 /permissive-)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00 _CRT_SECURE_NO_WARNINGS)
include_directories("${D}" native)
add_library(common STATIC native/common.cpp)
target_link_libraries(common PUBLIC bcrypt ws2_32)
add_library(cpyla_core STATIC native/vision.cpp native/motion.cpp native/forecast.cpp native/strategy.cpp native/projectiles.cpp native/ball.cpp
  native/controls.cpp native/device.cpp native/session.cpp native/replay.cpp native/trace.cpp
  native/cards.cpp native/benchmark.cpp native/observations.cpp native/objectives.cpp native/providers.cpp)
target_include_directories(cpyla_core PUBLIC "${CV}/include" "${D}/ort/build/native/include" "${FF}/include")
target_link_directories(cpyla_core PUBLIC "${CV}/x64/vc16/lib" "${D}/ort/runtimes/win-x64/native" "${FF}/lib")
target_link_libraries(cpyla_core PUBLIC common opencv_world4120 onnxruntime avcodec avutil swscale winhttp windowsapp)
target_precompile_headers(cpyla_core PRIVATE native/core.hpp)
set(CPYLA_RUNTIME
  "${CV}/x64/vc16/bin/opencv_world4120.dll"
  "${D}/ort/runtimes/win-x64/native/onnxruntime.dll"
  "${D}/ort/runtimes/win-x64/native/onnxruntime_providers_shared.dll"
  "${D}/dml/bin/x64-win/DirectML.dll"
  "${FF}/bin/avcodec-63.dll"
  "${FF}/bin/avutil-61.dll"
  "${FF}/bin/swresample-7.dll"
  "${FF}/bin/swscale-10.dll")
add_custom_target(cpyla-runtime
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:cpyla-engine>"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${CPYLA_RUNTIME} "$<TARGET_FILE_DIR:cpyla-engine>"
  DEPENDS ${CPYLA_RUNTIME}
  VERBATIM)
add_dependencies(cpyla_core cpyla-runtime)
add_executable(cpyla-engine native/main.cpp)
target_link_libraries(cpyla-engine PRIVATE cpyla_core)
add_executable(cpyla-tests tests/tests.cpp tests/offline.cpp tests/hud.cpp tests/combat.cpp
  tests/navigation.cpp tests/ball.cpp tests/terrain.cpp tests/continuity.cpp tests/modes.cpp tests/providers.cpp)
target_link_libraries(cpyla-tests PRIVATE cpyla_core)
if(NOT PROFILE STREQUAL "core-only")
  add_executable(CPyla WIN32 native/launcher.cpp)
  target_link_libraries(CPyla PRIVATE common shell32)
  if(PROFILE STREQUAL "native-web")
    target_sources(CPyla PRIVATE native/web.cpp)
    target_compile_definitions(CPyla PRIVATE NATIVE_WEB)
  endif()
endif()
enable_testing()
add_test(NAME contracts COMMAND cpyla-tests)
add_test(NAME offline COMMAND cpyla-tests --offline)
add_test(NAME inference COMMAND cpyla-engine --self-test)
set_tests_properties(contracts offline inference PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")
