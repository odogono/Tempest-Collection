# Copies SRC into DST directory if SRC exists; prints a non-fatal status message otherwise.
# Optional arguments:
#   WHAT          Target label for status output (default: t81_runtime)
#   BUILD_SCRIPT  Script path to mention when SRC is absent (default: tools/build_mame.sh)
#   VAR           CMake cache variable name to mention when SRC is absent (default: T81_CORE_PATH)
if(NOT DEFINED WHAT OR WHAT STREQUAL "")
  set(WHAT "t81_runtime")
endif()
if(NOT DEFINED BUILD_SCRIPT OR BUILD_SCRIPT STREQUAL "")
  set(BUILD_SCRIPT "tools/build_mame.sh")
endif()
if(NOT DEFINED VAR OR VAR STREQUAL "")
  set(VAR "T81_CORE_PATH")
endif()

if(EXISTS "${SRC}")
  file(MAKE_DIRECTORY "${DST}")
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SRC}" "${DST}"
    RESULT_VARIABLE rc
  )
  if(NOT rc EQUAL 0)
    message(FATAL_ERROR "Failed to copy ${SRC} to ${DST} (exit ${rc})")
  endif()
else()
  message(STATUS "${WHAT}: runtime artifact not found at ${SRC}; build with 'bash ${BUILD_SCRIPT}' (or set -D${VAR}=...)")
endif()
