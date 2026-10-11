add_library(lsfg-vk-config STATIC
  "src/config.cpp")

target_include_directories(lsfg-vk-config
  PUBLIC "include")

set_target_properties(lsfg-vk-config PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON)

if(LSFGVK_INSTALL_LIBRARIES)
  install(TARGETS lsfg-vk-config
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
  install(DIRECTORY "include/lsfg-vk-utils"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/lsfg-vk-utils"
    FILES_MATCHING PATTERN "*.hpp")
endif()
