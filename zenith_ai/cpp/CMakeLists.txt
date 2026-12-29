cmake_minimum_required(VERSION 3.20)
project(zenith_triage CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# ONNX Runtime (brew install onnxruntime). Later this is swapped for the target's runtime.
find_path(ORT_INCLUDE onnxruntime_cxx_api.h PATH_SUFFIXES onnxruntime HINTS /opt/homebrew/include /usr/local/include)
find_library(ORT_LIB onnxruntime HINTS /opt/homebrew/lib /usr/local/lib)
if(NOT ORT_INCLUDE OR NOT ORT_LIB)
  message(FATAL_ERROR "ONNX Runtime not found: run `brew install onnxruntime`")
endif()
find_package(nlohmann_json REQUIRED)   # brew install nlohmann-json

add_executable(zenith_triage src/main.cpp src/frame.cpp src/engine.cpp src/decide.cpp)
target_include_directories(zenith_triage PRIVATE ${ORT_INCLUDE} src)
target_link_libraries(zenith_triage PRIVATE ${ORT_LIB} nlohmann_json::nlohmann_json)
target_compile_options(zenith_triage PRIVATE -Wall -Wextra)
