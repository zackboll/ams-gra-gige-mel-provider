# Fail-closed CTest launcher (GIGE-MEL-SURFACE-OPTIONAL-R1).
#
#   cmake "-DMARKER=<exact line>" -DCHILD_TIMEOUT=<seconds> -P run_with_marker.cmake -- <program> [args...]
#
# Passes only if the child exits normally with status 0 AND prints the exact
# marker line exactly once on stdout. PASS_REGULAR_EXPRESSION is not used,
# because CTest then ignores the exit status. The child's stdout and stderr are
# echoed as they arrive, so the CTest log keeps them (sanitizer reports
# included). A signal, timeout or launch failure is reported as the text from
# execute_process and never treated as 0. Set CHILD_TIMEOUT below the CTest
# TIMEOUT so this script, not CTest, reports a child timeout.
cmake_minimum_required(VERSION 3.24)

if(NOT DEFINED MARKER OR MARKER STREQUAL "" OR MARKER MATCHES "[\r\n]")
  message(FATAL_ERROR "run_with_marker: MARKER must be one nonempty line")
endif()
if(NOT DEFINED CHILD_TIMEOUT OR NOT CHILD_TIMEOUT MATCHES "^[1-9][0-9]*$")
  message(FATAL_ERROR "run_with_marker: CHILD_TIMEOUT must be a positive integer number of seconds")
endif()

set(child)
set(separator FALSE)
math(EXPR last "${CMAKE_ARGC} - 1")
foreach(index RANGE 1 ${last})
  if(separator)
    list(APPEND child "${CMAKE_ARGV${index}}")
  elseif(CMAKE_ARGV${index} STREQUAL "--")
    set(separator TRUE)
  endif()
endforeach()
if(NOT child)
  message(FATAL_ERROR "run_with_marker: no child command after --")
endif()

execute_process(COMMAND ${child}
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout ERROR_VARIABLE stderr
  ECHO_OUTPUT_VARIABLE ECHO_ERROR_VARIABLE
  TIMEOUT ${CHILD_TIMEOUT})

set(problems)
if(NOT result STREQUAL "0")
  list(APPEND problems "child did not exit normally with status 0 (result: ${result})")
endif()
set(lines "\n${stdout}")
if(NOT lines MATCHES "\n$")
  string(APPEND lines "\n")
endif()
string(FIND "${lines}" "\n${MARKER}\n" first)
string(FIND "${lines}" "\n${MARKER}\n" final REVERSE)
if(first EQUAL -1)
  list(APPEND problems "marker line '${MARKER}' absent from stdout")
elseif(NOT first EQUAL final)
  list(APPEND problems "marker line '${MARKER}' printed more than once")
endif()

if(problems)
  list(JOIN problems "; " summary)
  message(FATAL_ERROR "run_with_marker: FAIL: ${summary}")
endif()
message(STATUS "run_with_marker: child exit 0 and marker verified")
