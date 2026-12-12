// A fully constant element lets DXC emit OpConstantComposite at -O2.
// Only the column_major HLSL member maps to a SPIR-V RowMajor member.
struct BufferElement {
    uint flag;
    column_major float4x3 transform;
    row_major float4x3 nativeTransform;
};

RWStructuredBuffer<BufferElement> outputBuffer;

[numthreads(1, 1, 1)]
void main(uint3 tid : SV_DispatchThreadID) {
    BufferElement item;
    item.flag = 7;
    item.transform = float4x3(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12);
    item.nativeTransform = item.transform;
    outputBuffer[tid.x] = item;
}
