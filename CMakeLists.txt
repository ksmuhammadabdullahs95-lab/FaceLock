cmake_minimum_required(VERSION 3.21)
project(FaceLock VERSION 2.0.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
option(FACELOCK_BUILD_TESTS "Build unit tests" ON)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out)

find_package(OpenCV CONFIG REQUIRED)
enable_testing()

# ---------------------------------------------------------------- portable unit tests (Linux + Windows)
if(FACELOCK_BUILD_TESTS)
  add_executable(test_core tests/test_core.cpp)
  add_executable(test_vision tests/test_vision.cpp)
  target_include_directories(test_vision PRIVATE ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(test_vision PRIVATE ${OpenCV_LIBS})
  add_test(NAME core_logic COMMAND test_core)
  add_test(NAME vision_and_models COMMAND test_vision)
  set_tests_properties(vision_and_models PROPERTIES ENVIRONMENT
    "FACELOCK_MODELS=${CMAKE_SOURCE_DIR}/models;FACELOCK_TESTDATA=${CMAKE_SOURCE_DIR}/tests/data")
endif()

# ---------------------------------------------------------------- Windows components
if(WIN32)
  enable_language(RC)
  add_compile_definitions(UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS WINVER=0x0A00 _WIN32_WINNT=0x0A00)
  if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # static CRT: nothing to install
    add_compile_options(/utf-8 /W3 /guard:cf /Gy /GS)
    add_link_options(/DYNAMICBASE /NXCOMPAT /guard:cf /HIGHENTROPYVA)
  endif()

  # Credential provider loaded by LogonUI
  add_library(FaceLockProvider SHARED src/provider/provider.cpp src/provider/provider.def src/provider/provider.rc)
  target_link_libraries(FaceLockProvider PRIVATE advapi32 ole32 shlwapi user32 gdi32 secur32 crypt32 bcrypt ncrypt wtsapi32 uuid)

  # Face matcher run at the sign-in screen
  add_executable(FaceLockAuth src/auth/facelock_auth.cpp)
  target_include_directories(FaceLockAuth PRIVATE ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(FaceLockAuth PRIVATE ${OpenCV_LIBS} advapi32 crypt32 bcrypt ncrypt)

  # Management app (also the installer's command-line helper); manifest comes from app.rc
  add_executable(FaceLock WIN32 src/app/facelock_app.cpp src/app/app.rc)
  target_include_directories(FaceLock PRIVATE ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(FaceLock PRIVATE ${OpenCV_LIBS} gdiplus dwmapi comctl32 shell32 ole32 advapi32 crypt32 bcrypt ncrypt)
  if(MSVC)
    target_link_options(FaceLock PRIVATE /MANIFEST:NO)
  endif()

  foreach(t FaceLock FaceLockAuth)           # models next to the binaries (self-test, local runs)
    add_custom_command(TARGET ${t} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${CMAKE_SOURCE_DIR}/models $<TARGET_FILE_DIR:${t}>/models)
  endforeach()

  if(FACELOCK_BUILD_TESTS)   # needs an elevated shell (creates and deletes a CNG test key)
    add_test(NAME windows_selftest COMMAND FaceLock --selftest ${CMAKE_BINARY_DIR}/selftest.txt)
  endif()
endif()
