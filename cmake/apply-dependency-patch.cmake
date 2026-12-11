get_filename_component(_source_parent "${SOURCE}" DIRECTORY)
# An unpacked tarball inside the engine checkout is its own patch root.
set(ENV{GIT_CEILING_DIRECTORIES} "${_source_parent}")

execute_process(COMMAND git apply --reverse --check "${PATCH}"
    WORKING_DIRECTORY "${SOURCE}" RESULT_VARIABLE already_applied ERROR_QUIET)
if(NOT already_applied EQUAL 0)
    execute_process(COMMAND git apply "${PATCH}"
        WORKING_DIRECTORY "${SOURCE}" COMMAND_ERROR_IS_FATAL ANY)
endif()
