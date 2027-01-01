# Samplers of a base.hlsli that is included by another file have to give a clear error where they can't be bound
file(REMOVE_RECURSE "${WORK_DIR}")
file(WRITE "${WORK_DIR}/base.hlsli" "SamplerState LinearWrap;\n#define HALF 0.5\n")
file(WRITE "${WORK_DIR}/nested.hlsli" "#include \"base.hlsli\"\n")
file(WRITE "${WORK_DIR}/custom.hlsli" "SamplerState customSampler;\n")

function(check name first_line sampler expected)
    file(WRITE "${WORK_DIR}/${name}_fs.hlsl" "${first_line}
Texture2D u_tex0;
float4 main(float2 uv : TEXCOORD0) : SV_Target0 { return u_tex0.Sample(${sampler}, uv) * 0.5; }
")
    foreach(target ${ARGN})
        execute_process(
            COMMAND "${AXSLCC}" -a -t ${target} -I "${WORK_DIR}" -o "${WORK_DIR}/${name}_${target}"
                    "${WORK_DIR}/${name}_fs.hlsl"
            RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
        if(expected STREQUAL "error")
            if(result EQUAL 0 OR NOT output MATCHES "Sampler '${sampler}' .*Include base.hlsli directly in the shader")
                message(FATAL_ERROR "${name}, ${target}: expected the error about base.hlsli, got ${result}:\n${output}")
            endif()
        elseif(NOT result EQUAL 0)
            message(FATAL_ERROR "${name}, ${target}: expected no error, got ${result}:\n${output}")
        endif()
    endforeach()
endfunction()

# The Direct3D targets need fxc, which is only available on Windows
if(CMAKE_HOST_WIN32)
    set(d3d11 d3d11)
    set(d3d12 d3d12)
endif()

check(nested "#include \"nested.hlsli\"" LinearWrap error gl-330 gles-300 vk ${d3d12})
check(nested "#include \"nested.hlsli\"" LinearWrap ok ${d3d11} mtl)
check(custom_in_file "#include \"custom.hlsli\"" customSampler error gl-330 gles-300 vk ${d3d12})
check(direct "#include \"base.hlsli\"" LinearWrap ok gl-330 gles-300 vk ${d3d11} ${d3d12} mtl)
check(own "#include \"nested.hlsli\"\nSamplerState mySampler;" mySampler ok gl-330 gles-300 vk ${d3d11} ${d3d12} mtl)
