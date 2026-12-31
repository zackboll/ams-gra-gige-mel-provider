# Fail-closed CTest launcher (GIGE-MEL-SURFACE-OPTIONAL-R1, GIGE-MEL-QA-PASS-REGEX).
#
#   cmake "-DMARKER=<exact line>" [-DEXPECTED_EXIT=<status>] -DCHILD_TIMEOUT=<seconds>
#         -P run_with_marker.cmake -- <program> [args...]
#   cmake "-DLINE_REGEX=<regex>"  [-DEXPECTED_EXIT=<status>] -DCHILD_TIMEOUT=<seconds>
#         -P run_with_marker.cmake -- <program> [args...]
#
# Passes only if BOTH hold:
#   - the child exits normally with exactly EXPECTED_EXIT (0 to 255, default 0);
#   - exactly one line of the child's stdout is the required evidence:
#       MARKER      the line equals MARKER;
#       LINE_REGEX  the whole line matches the regex (it is anchored ^(...)$).
# Exactly one of MARKER and LINE_REGEX is given. PASS_REGULAR_EXPRESSION is not
# used, because CTest then ignores the exit status. Stderr never supplies the
# evidence. The child's stdout and stderr are echoed as they arrive, so the
# CTest log keeps them (late sanitizer reports included). A signal, timeout or
# launch failure is reported as the text from execute_process, which never
# equals a numeric status. Set CHILD_TIMEOUT below the CTest TIMEOUT so this
# script, not CTest, reports a child timeout.
#
# Child arguments are passed through unchanged, including empty arguments,
# spaces, semicolons, brackets, quotes and '$'. An argument that is itself an
# execute_process keyword (for example COMMAND) is refused rather than
# reinterpreted.
cmake_minimum_required(VERSION 3.24)

if(DEFINED MARKER AND DEFINED LINE_REGEX)
  message(FATAL_ERROR "run_with_marker: give MARKER or LINE_REGEX, not both")
elseif(DEFINED MARKER)
  if(MARKER STREQUAL "" OR MARKER MATCHES "[\r\n]")
    message(FATAL_ERROR "run_with_marker: MARKER must be one nonempty line")
  endif()
  set(evidence "marker")
elseif(DEFINED LINE_REGEX)
  if(LINE_REGEX STREQUAL "" OR LINE_REGEX MATCHES "[\r\n]")
    message(FATAL_ERROR "run_with_marker: LINE_REGEX must be one nonempty line")
  endif()
  set(evidence "output line")
else()
  message(FATAL_ERROR "run_with_marker: MARKER or LINE_REGEX is required")
endif()
if(NOT DEFINED EXPECTED_EXIT)
  set(EXPECTED_EXIT 0)
elseif(NOT EXPECTED_EXIT MATCHES "^(0|[1-9][0-9]?|1[0-9][0-9]|2[0-4][0-9]|25[0-5])$")
  message(FATAL_ERROR "run_with_marker: EXPECTED_EXIT must be an exit status from 0 to 255")
endif()
if(NOT DEFINED CHILD_TIMEOUT OR NOT CHILD_TIMEOUT MATCHES "^[1-9][0-9]*$")
  message(FATAL_ERROR "run_with_marker: CHILD_TIMEOUT must be a positive integer number of seconds")
endif()

# Rebuild the child command as quoted CMake arguments, so no list expansion
# can split or drop an argument.
set(keywords COMMAND WORKING_DIRECTORY TIMEOUT RESULT_VARIABLE RESULTS_VARIABLE OUTPUT_VARIABLE
  ERROR_VARIABLE INPUT_FILE OUTPUT_FILE ERROR_FILE OUTPUT_QUIET ERROR_QUIET COMMAND_ECHO
  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_STRIP_TRAILING_WHITESPACE ENCODING
  ECHO_OUTPUT_VARIABLE ECHO_ERROR_VARIABLE COMMAND_ERROR_IS_FATAL)
set(child "")
set(child_arguments 0)
set(separator FALSE)
math(EXPR last "${CMAKE_ARGC} - 1")
foreach(index RANGE 1 ${last})
  if(separator)
    set(argument "${CMAKE_ARGV${index}}")
    if(argument IN_LIST keywords)
      message(FATAL_ERROR "run_with_marker: child argument '${argument}' is an execute_process keyword")
    endif()
    string(REPLACE "\\" "\\\\" argument "${argument}")
    string(REPLACE "\"" "\\\"" argument "${argument}")
    string(REPLACE "$" "\\$" argument "${argument}")
    string(APPEND child " \"${argument}\"")
    math(EXPR child_arguments "${child_arguments} + 1")
  elseif(CMAKE_ARGV${index} STREQUAL "--")
    set(separator TRUE)
  endif()
endforeach()
if(child_arguments EQUAL 0)
  message(FATAL_ERROR "run_with_marker: no child command after --")
endif()

cmake_language(EVAL CODE "execute_process(COMMAND${child}
  RESULT_VARIABLE result
  OUTPUT_VARIABLE stdout ERROR_VARIABLE stderr
  ECHO_OUTPUT_VARIABLE ECHO_ERROR_VARIABLE
  TIMEOUT ${CHILD_TIMEOUT})")

# Problems are joined as a plain string: a marker may itself contain ';'. A
# function, not a macro, so backslashes in a regex are not re-parsed.
set(problems "")
function(problem text)
  if(problems STREQUAL "")
    set(problems "${text}" PARENT_SCOPE)
  else()
    set(problems "${problems}; ${text}" PARENT_SCOPE)
  endif()
endfunction()
if(NOT "${result}" STREQUAL "${EXPECTED_EXIT}")
  problem("child did not exit normally with status ${EXPECTED_EXIT} (result: ${result})")
endif()
if(DEFINED MARKER)
  set(lines "\n${stdout}")
  if(NOT lines MATCHES "\n$")
    string(APPEND lines "\n")
  endif()
  string(FIND "${lines}" "\n${MARKER}\n" first)
  string(FIND "${lines}" "\n${MARKER}\n" final REVERSE)
  if(first EQUAL -1)
    problem("marker line '${MARKER}' absent from stdout")
  elseif(NOT first EQUAL final)
    problem("marker line '${MARKER}' printed more than once")
  endif()
else()
  # Walk stdout line by line without list splitting (lines may hold ';' or '[').
  set(matches 0)
  set(rest "${stdout}")
  while(NOT rest STREQUAL "")
    string(FIND "${rest}" "\n" newline)
    if(newline EQUAL -1)
      set(line "${rest}")
      set(rest "")
    else()
      string(SUBSTRING "${rest}" 0 ${newline} line)
      math(EXPR next "${newline} + 1")
      string(SUBSTRING "${rest}" ${next} -1 rest)
    endif()
    if(line MATCHES "^(${LINE_REGEX})$")
      math(EXPR matches "${matches} + 1")
    endif()
  endwhile()
  if(matches EQUAL 0)
    problem("no stdout line matches LINE_REGEX '${LINE_REGEX}'")
  elseif(matches GREATER 1)
    problem("${matches} stdout lines match LINE_REGEX '${LINE_REGEX}' (ambiguous)")
  endif()
endif()

if(NOT problems STREQUAL "")
  message(FATAL_ERROR "run_with_marker: FAIL: ${problems}")
endif()
message(STATUS "run_with_marker: child exit ${EXPECTED_EXIT} and ${evidence} verified")
