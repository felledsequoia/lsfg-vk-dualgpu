add_library(lsfg-vk-pipeline STATIC
  "src/library/dll.cpp"
  "src/library.cpp"
  "src/pipelines/v3_1.cpp"
  "src/pipeline.cpp"
  "src/lsfgvk.cpp")

target_include_directories(lsfg-vk-pipeline
  PUBLIC "include")

target_link_libraries(lsfg-vk-pipeline
  PRIVATE lsfg-vk-helper)

set_target_properties(lsfg-vk-pipeline PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON)

target_compile_options(lsfg-vk-pipeline PRIVATE
  $<$<CXX_COMPILER_ID:Clang>:-fconstexpr-steps=4290000000>
  $<$<CXX_COMPILER_ID:GNU>:-fconstexpr-ops-limit=4290000000>)

if(LSFGVK_INSTALL_LIBRARIES)
  install(TARGETS lsfg-vk-pipeline
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
  install(DIRECTORY "include/lsfg-vk"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/lsfg-vk"
    FILES_MATCHING PATTERN "*.hpp")
endif()
