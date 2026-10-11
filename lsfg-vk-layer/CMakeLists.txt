add_library(lsfg-vk-layer SHARED
  "src/modes/vsync.cpp"
  "src/hooks.cpp"
  "src/logger.cpp"
  "src/wrapper.cpp"
  "src/layer.cpp")

target_link_libraries(lsfg-vk-layer
  PRIVATE lsfg-vk-config
  PRIVATE lsfg-vk-helper
  PRIVATE lsfg-vk-pipeline)

set_target_properties(lsfg-vk-layer PROPERTIES
  CXX_VISIBILITY_PRESET hidden)

target_link_options(lsfg-vk-layer PRIVATE
  "LINKER:--exclude-libs,ALL") # Exclude symbols from archives

if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  target_compile_options(lsfg-vk-layer PRIVATE
    -Wno-unsafe-buffer-usage) # Required due to various C-style arrays
endif()

if(LSFGVK_LAYER_MULTILIB_X86)
  set(_layer_name_suffix "_x86")
  set(_layer_file_suffix ".x86")
endif()

configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/VkLayer_LSFGVK_frame_generation.json.in"
  "${CMAKE_CURRENT_BINARY_DIR}/VkLayer_LSFGVK_frame_generation.json"
  @ONLY)

set_target_properties(lsfg-vk-layer PROPERTIES
  OUTPUT_NAME "lsfg-vk-layer${_layer_file_suffix}")

install(TARGETS lsfg-vk-layer
  LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/VkLayer_LSFGVK_frame_generation.json"
  DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/vulkan/implicit_layer.d"
  RENAME "VkLayer_LSFGVK_frame_generation${_layer_file_suffix}.json")
