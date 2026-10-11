cmake_minimum_required(VERSION 3.10)

project(lsfg-vk
  DESCRIPTION "Lossless Scaling Frame Generation on Linux"
  LANGUAGES CXX)

set(LSFGVK_LAYER_LIBRARY_PATH "liblsfg-vk-layer.so" CACHE STRING
  "Change where Vulkan looks for the layer library")
option(LSFGVK_LAYER_MULTILIB_X86
  "Build the Vulkan layer for 32-bit multilib" OFF)
option(LSFGVK_MANAGED
  "Indicate that lsfg-vk is maintained by a package manager" OFF)
option(LSFGVK_BUILD_LAYER
  "Build the Vulkan layer for lsfg-vk" ON)
option(LSFGVK_BUILD_UI
  "Build the user interface for lsfg-vk" OFF)
option(LSFGVK_BUILD_CLI
  "Build the command line interface for lsfg-vk" ON)
option(LSFGVK_INSTALL_LIBRARIES
  "Install libraries and include headers" OFF)

include(GNUInstallDirs)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_compile_definitions(LSFGVK_MANAGED=$<BOOL:${LSFGVK_MANAGED}>)

include_directories(SYSTEM "thirdparty")

include(cmake/Diagnostics.cmake)
include(cmake/Version.cmake)

add_subdirectory(lsfg-vk-helper)
add_subdirectory(lsfg-vk-pipeline)
add_subdirectory(lsfg-vk-config)
if(LSFGVK_BUILD_LAYER)
  add_subdirectory(lsfg-vk-layer)
endif()
if(LSFGVK_BUILD_UI)
  add_subdirectory(lsfg-vk-ui)
endif()
if(LSFGVK_BUILD_CLI)
  add_subdirectory(lsfg-vk-cli)
endif()
