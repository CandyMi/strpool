execute_process(
  COMMAND "${DIGEST_DEFAULT}"
  RESULT_VARIABLE default_status
  OUTPUT_VARIABLE default_output)
execute_process(
  COMMAND "${DIGEST_FALLBACK}"
  RESULT_VARIABLE fallback_status
  OUTPUT_VARIABLE fallback_output)

if(NOT default_status EQUAL 0)
  message(FATAL_ERROR "default digest program failed: ${default_status}")
endif()
if(NOT fallback_status EQUAL 0)
  message(FATAL_ERROR "fallback digest program failed: ${fallback_status}")
endif()
if(NOT default_output STREQUAL fallback_output)
  message(FATAL_ERROR "strhash int128/fallback digests differ")
endif()

message(STATUS "strhash int128/fallback digests match")
