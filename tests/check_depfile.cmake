set(SOURCE_DIR "${WORK_DIR}/shader files")
file(REMOVE_RECURSE "${WORK_DIR}")
file(WRITE "${SOURCE_DIR}/base.hlsli" "#define BASE_VALUE 1.0\n")
file(WRITE "${SOURCE_DIR}/inner.hlsli" "#define INNER_VALUE 2.0\n")
file(WRITE "${SOURCE_DIR}/outer.hlsli" "#include \"inner.hlsli\"\n")
file(WRITE "${SOURCE_DIR}/unused.hlsli" "#define UNUSED_VALUE 3.0\n")
file(WRITE "${SOURCE_DIR}/variant.hlsli" "#define VARIANT_VALUE 4.0\n")
file(WRITE "${SOURCE_DIR}/depfile_fs.hlsl" [==[
#include "base.hlsli"
#include "outer.hlsli"
#ifdef USE_VARIANT
#include "variant.hlsli"
#else
#define VARIANT_VALUE 0.0
#endif

float4 main() : SV_Target0
{
    return float4(BASE_VALUE, INNER_VALUE, VARIANT_VALUE, 1.0);
}
]==])

function(check_depfile name outputs includes)
    execute_process(
        COMMAND "${AXSLCC}" -t gl -t vk ${ARGN} --depfile "${WORK_DIR}/${name}.d" -o "${SOURCE_DIR}/${name}"
                "${SOURCE_DIR}/depfile_fs.hlsl"
        COMMAND_ERROR_IS_FATAL ANY)

    set(targets "")
    foreach(output IN LISTS outputs)
        if(NOT EXISTS "${SOURCE_DIR}/${output}")
            message(FATAL_ERROR "Missing output: ${output}")
        endif()
        list(APPEND targets "${SOURCE_DIR}/${output}")
    endforeach()
    list(JOIN targets "|" targets)

    set(expected "${targets}: ${SOURCE_DIR}/depfile_fs.hlsl")
    string(REPLACE " " "\\ " expected "${expected}")
    string(REPLACE ":\\ " ": " expected "${expected}")
    string(REPLACE "|" " " expected "${expected}")
    foreach(include IN LISTS includes)
        string(REPLACE " " "\\ " include "${SOURCE_DIR}/${include}")
        string(APPEND expected " \\\n  ${include}")
    endforeach()
    string(APPEND expected "\n")

    file(READ "${WORK_DIR}/${name}.d" depfile)
    if(NOT depfile STREQUAL expected)
        message(FATAL_ERROR "Unexpected dependency file ${name}.d:\n${depfile}\nExpected:\n${expected}")
    endif()
endfunction()

check_depfile(archive "archive" "base.hlsli;inner.hlsli;outer.hlsli" -a)
check_depfile(variant "variant" "base.hlsli;inner.hlsli;outer.hlsli;variant.hlsli" -a -D USE_VARIANT=1)
check_depfile(separate "separate.glsl330;separate.spv" "base.hlsli;inner.hlsli;outer.hlsli")
