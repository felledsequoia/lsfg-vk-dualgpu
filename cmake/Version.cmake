set(LSFGVK_VERSION "2.0.0")

# Define helper function for executing git commands
function(exec_git output_var)
  execute_process(
    COMMAND ${GIT_EXECUTABLE} ${ARGN}
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    OUTPUT_VARIABLE _output_var
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE _result_var
    ERROR_QUIET
  )
  set(${output_var} "${_output_var}" PARENT_SCOPE)
  if(NOT _output_var)
    set(${output_var} ${_result_var} PARENT_SCOPE)
  endif()
endfunction()

# Try to query updated version from git tags
find_package(Git QUIET)
if(GIT_EXECUTABLE)
  exec_git(_git_is_shallow rev-parse --is-shallow-repository)
  if(_git_is_shallow STREQUAL "true")
    set(_git_tag "unknown")
    exec_git(_git_revcount rev-list --count HEAD)
  else()
    exec_git(_git_tag describe --tags --abbrev=0)
    exec_git(_git_revcount rev-list --count ${_git_tag}..HEAD)
  endif()
  exec_git(_git_sha rev-parse --short=7 HEAD)
  exec_git(_git_is_clean diff --quiet --exit-code HEAD)

  # Ensure hardcoded version matches te git tag
  if(NOT LSFGVK_VERSION STREQUAL _git_tag)
    message(WARNING "Git tag mismatch! (${LSFGVK_VERSION} != ${_git_tag})")
    set(LSFGVK_VERSION "${_git_tag}")
  endif()

  # Set version string based on git information
  set(_git_dirty "")
  if(NOT _git_is_clean EQUAL 0)
    set(_git_dirty "-dirty")
  endif()

  set(LSFGVK_VERSION "${_git_tag}.r${_git_revcount}.g${_git_sha}${_git_dirty}")
  if(_git_revcount STREQUAL "0")
    set(LSFGVK_VERSION "${_git_tag}${_git_dirty}")
  endif()
endif()

# Warning: Only updated at configure time.
add_compile_definitions(LSFGVK_VERSION="${LSFGVK_VERSION}")
