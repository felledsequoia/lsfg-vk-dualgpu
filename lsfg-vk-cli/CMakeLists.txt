add_executable(lsfg-vk-cli
  "src/benchmark.cpp"
  "src/debug.cpp"
  "src/healthcheck.cpp"
  "src/validate.cpp"
  "src/main.cpp")

target_link_libraries(lsfg-vk-cli
  PRIVATE lsfg-vk-helper
  PRIVATE lsfg-vk-pipeline
  PRIVATE lsfg-vk-config)

if(LSFGVK_CUSTOM_DEBUG)
  target_compile_options(lsfg-vk-cli PRIVATE
    -Wno-unsafe-buffer-usage) # Required due to C args parsing
endif()

install(TARGETS lsfg-vk-cli
  RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
