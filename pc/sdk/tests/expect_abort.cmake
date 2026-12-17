# Passes if "${BIN} ${TEST}" exits abnormally with ${MESSAGE} on stderr.
execute_process(COMMAND "${BIN}" "${TEST}" RESULT_VARIABLE rc ERROR_VARIABLE err)
if (rc EQUAL 0)
  message(FATAL_ERROR "${TEST} exited normally; it should have aborted")
endif ()
string(FIND "${err}" "${MESSAGE}" at)
if (at EQUAL -1)
  message(FATAL_ERROR "${TEST} failed without the expected message:\n${err}")
endif ()
