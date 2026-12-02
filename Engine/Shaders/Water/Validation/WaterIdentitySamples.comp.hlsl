// Testing only. Read the original Water raster samples and hardware resolves
// for the same pixel, without writing any camera attachment.
[[vk::binding(0, 0)]] Texture2DMS<uint4, 4> rasterIdentity;
[[vk::binding(1, 0)]] RWStructuredBuffer<uint4> witness;
[[vk::binding(2, 0)]] Texture2DMS<float4, 4> rasterColor;
[[vk::binding(3, 0)]] Texture2DMS<float, 4> rasterDepth;
[[vk::binding(4, 0)]] Texture2D<float4> resolvedColor;
[[vk::binding(5, 0)]] Texture2D<float> resolvedDepth;

struct ObservePixel
{
	uint2 pixel;
	uint firstRow;
	uint rowCapacity;
};
[[vk::push_constant]] ConstantBuffer<ObservePixel> observe;

[numthreads(1, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID)
{
	// The parent records exactly one workgroup for a chosen numeric pixel. This
	// guard prevents an accidental larger dispatch from racing the same rows.
	if (any(dispatchId != uint3(0, 0, 0))) return;
	uint width, height, samples;
	rasterIdentity.GetDimensions(width, height, samples);
	uint rows, stride;
	witness.GetDimensions(rows, stride);
	if (samples != 4u || stride != 16u || rows != observe.rowCapacity
		|| any(observe.pixel >= uint2(width, height))
		|| observe.firstRow > rows || rows - observe.firstRow < 12u) return;
	const int2 pixel = int2(observe.pixel);
	float4 depth;
	[unroll] for (uint sample = 0u; sample < 4u; ++sample)
	{
		witness[observe.firstRow + 1u + sample] = rasterIdentity.Load(pixel, sample);
		witness[observe.firstRow + 5u + sample] = asuint(rasterColor.Load(pixel, sample));
		depth[sample] = rasterDepth.Load(pixel, sample);
	}
	witness[observe.firstRow + 9u] = asuint(depth);
	witness[observe.firstRow + 10u] = asuint(resolvedColor.Load(int3(pixel, 0)));
	witness[observe.firstRow + 11u] = uint4(asuint(resolvedDepth.Load(int3(pixel, 0))), 0, 0, 0);
	// Distinct from the old identity-only witness and untouched staging rows.
	witness[observe.firstRow] = uint4(observe.pixel, samples, 0x57415334u);
}
