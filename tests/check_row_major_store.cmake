execute_process(
    COMMAND "${AXSLCC}" -t mtl -O0 -o "${OUTPUT}" "${INPUT}"
    COMMAND_ERROR_IS_FATAL ANY)

file(READ "${OUTPUT}" msl)
if(NOT msl MATCHES "=[ \t]*BufferElement\\{[ \t]*transpose\\(")
    message(FATAL_ERROR "Expected a transpose in the whole buffer element store:\n${msl}")
endif()
