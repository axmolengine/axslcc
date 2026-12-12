execute_process(
    COMMAND "${AXSLCC}" -t mtl -O2 -o "${OUTPUT}" "${INPUT}"
    COMMAND_ERROR_IS_FATAL ANY)

file(READ "${OUTPUT}" msl)
# Both members use the same SPIR-V matrix constant. Only the first needs conversion.
if(NOT msl MATCHES "=[ \t]*BufferElement\\{[ \t]*7u,[ \t]*transpose\\(float4x3\\(" OR
   NOT msl MATCHES "\\)\\),[ \t]*float4x3\\(")
    message(FATAL_ERROR "Expected conversion only for the RowMajor member:\n${msl}")
endif()
