set(SOURCE_DIR "${WORK_DIR}/shader files")
set(BUILD_DIR "${WORK_DIR}/build")
file(REMOVE_RECURSE "${WORK_DIR}")
file(WRITE "${SOURCE_DIR}/value.hlsli" "#define VALUE 2.0\n")
file(WRITE "${SOURCE_DIR}/depfile_fs.hlsl" [==[
#include "value.hlsli"

float4 main() : SV_Target0
{
    return float4(VALUE, 0.0, 0.0, 1.0);
}
]==])
file(WRITE "${SOURCE_DIR}/CMakeLists.txt" [==[
cmake_minimum_required(VERSION 3.23)
project(depfile_rebuild LANGUAGES NONE)
set(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/depfile_fs")
add_custom_command(
    OUTPUT "${OUTPUT}.glsl330"
    COMMAND "${AXSLCC}" -t gl --depfile "${OUTPUT}.d" -o "${OUTPUT}" "${CMAKE_CURRENT_SOURCE_DIR}/depfile_fs.hlsl"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/depfile_fs.hlsl"
    DEPFILE "${OUTPUT}.d"
    VERBATIM)
add_custom_target(shaders ALL DEPENDS "${OUTPUT}.glsl330")
]==])

function(build_and_expect value)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" --build "${BUILD_DIR}" --config Release
        COMMAND_ERROR_IS_FATAL ANY)
    file(READ "${BUILD_DIR}/depfile_fs.glsl330" glsl)
    if(NOT glsl MATCHES "vec4\\(${value},")
        message(FATAL_ERROR "Expected ${value} in the compiled shader:\n${glsl}")
    endif()
endfunction()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -S "${SOURCE_DIR}" -B "${BUILD_DIR}" -G "${GENERATOR}"
            "-DCMAKE_MAKE_PROGRAM=${MAKE_PROGRAM}" "-DAXSLCC=${AXSLCC}"
    COMMAND_ERROR_IS_FATAL ANY)
build_and_expect("2\\.0")

execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 2)
file(WRITE "${SOURCE_DIR}/value.hlsli" "#define VALUE 3.0\n")
build_and_expect("3\\.0")
