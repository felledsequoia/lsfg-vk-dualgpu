add_library(lsfg-vk-helper STATIC
  "src/vkhelper.cpp")

target_include_directories(lsfg-vk-helper
  PUBLIC "include")

set_target_properties(lsfg-vk-helper PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON)
