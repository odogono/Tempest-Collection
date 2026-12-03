# Copies SRC into DST directory if SRC exists; prints a non-fatal status message otherwise.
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
  message(STATUS "t81_runtime: core not found at ${SRC}; build with 'bash tools/build_mame.sh' (or set -DT81_CORE_PATH=...)")
endif()
