if(NOT DEFINED TARGET)
    set(TARGET "mtl")
endif()

execute_process(
    COMMAND "${AXSLCC}" -t "${TARGET}" -O2 -o "${OUTPUT}" "${INPUT}"
    COMMAND_ERROR_IS_FATAL ANY)

if("${TARGET}" STREQUAL "mtl")
    file(READ "${OUTPUT}" msl)
    # Both members use the same SPIR-V matrix constant. Only the first needs conversion.
    if(NOT msl MATCHES "=[ \t]*BufferElement\\{[ \t]*7u,[ \t]*transpose\\(float4x3\\(" OR
       NOT msl MATCHES "\\)\\),[ \t]*float4x3\\(")
        message(FATAL_ERROR "Expected conversion only for the RowMajor member:\n${msl}")
    endif()
elseif("${TARGET}" MATCHES "^gl-")
    string(REGEX REPLACE "^gl-" "" _gl_ver "${TARGET}")
    file(READ "${OUTPUT}${_gl_ver}" glsl)
    if(glsl MATCHES "BufferElement\\(")
        message(FATAL_ERROR "Unexpected BufferElement(...) struct constructor in constant row-major GLSL store:\n${glsl}")
    endif()
    if(NOT glsl MATCHES "\\.flag[ \t]*=[ \t]*7u;" OR
       NOT glsl MATCHES "\\.transform[ \t]*=[ \t]*mat4x3\\(" OR
       NOT glsl MATCHES "\\.nativeTransform[ \t]*=[ \t]*mat4x3\\(")
        message(FATAL_ERROR "Expected member-by-member constant store in GLSL output:\n${glsl}")
    endif()
else()
    message(FATAL_ERROR "Unsupported TARGET=${TARGET}")
endif()
