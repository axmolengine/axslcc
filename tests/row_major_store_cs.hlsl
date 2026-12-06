// DXC transposes the matrix representation, so HLSL column_major maps to SPIR-V RowMajor.
struct BufferElement {
    column_major float3x4 matrix;
    float4 extra;
};

RWStructuredBuffer<BufferElement> outputBuffer;

[numthreads(1, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    float value = float(tid.x);
    BufferElement item;
    item.matrix = float3x4(value, 1, 2, 3, 4, value, 6, 7, 8, 9, value, 11);
    item.extra = float4(value, 13, 14, 15);
    outputBuffer[tid.x] = item;
}
