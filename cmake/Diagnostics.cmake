if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(STATUS "Building with clang-specific diagnostics")
    set(LSFGVK_CUSTOM_DEBUG ON)

    set(CMAKE_CXX_CLANG_TIDY clang-tidy) # See .clang-tidy files

    add_compile_options(
      # By default, enable all warnings
      -Weverything
      -Wno-unknown-warning-option
      # We do not care about compatibilty with older C++ standards
      -Wno-pre-c++20-compat-pedantic
      -Wno-c++98-compat-pedantic
      -Wno-missing-designated-field-initializers
      # Some warnings are incompatible with other warnings
      -Wno-switch-default
      # These warnings are a personal preference
      -Wno-cast-function-type-strict
      -Wno-unused-macros
      -Wno-padded
    )
  endif()
endif()
