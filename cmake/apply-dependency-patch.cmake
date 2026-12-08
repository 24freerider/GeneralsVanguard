execute_process(COMMAND git apply --reverse --check "${PATCH}"
    WORKING_DIRECTORY "${SOURCE}" RESULT_VARIABLE already_applied ERROR_QUIET)
if(NOT already_applied EQUAL 0)
    execute_process(COMMAND git apply "${PATCH}"
        WORKING_DIRECTORY "${SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
endif()
