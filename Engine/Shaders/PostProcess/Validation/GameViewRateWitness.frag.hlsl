// Testing-only wrapper. Preserve the stock material, color and identity outputs.
// The admitted opaque draw uses a CPU-qualified mask of full coarse footprints.
#define main TerraDefaultSurfaceEntry
#define TERRAENGINE_VULKAN_CONVENTIONAL_VISIBILITY_IDENTITY 1
#include "../../Default/Default.frag.hlsl"
#undef main

// The immutable header and mask follow GameViewRateWitnessProtocol.h. The
// independent Testing set2 keeps the normal task/mesh set1 unchanged.
[[vk::binding(0,2)]] RWByteAddressBuffer rateWitness;

void RecordCenterRate(PSIn input, uint actualRate)
{
	uint bytes;
	rateWitness.GetDimensions(bytes);
	if (bytes < 160u || !all(isfinite(input.position.xy))) return;
	const uint2 extent = rateWitness.Load2(8u);
	const int2 pixel = int2(floor(input.position.xy));
	if (any(pixel < 0) || any(uint2(pixel) >= extent)) return;
	const uint expectedIdentity = rateWitness.Load(20u);
	const uint expectedStats = rateWitness.Load(24u);
	const uint identity = input.objectIdentity.x != 0u ? input.objectIdentity.x : SceneUniforms.selectedVirtualPageNeedOffset;
	if (identity != expectedIdentity || SceneUniforms.statsSlotIndex != expectedStats) return;
	const uint maskOffset = rateWitness.Load(32u);
	const uint counters = rateWitness.Load(36u);
	const uint bit = uint(pixel.y) * extent.x + uint(pixel.x);
	// CPU admission checks the sizes, offsets and independent mask digest. At
	// execution, also bound the single mask read and all histogram writes.
	if (maskOffset > bytes - 4u || (bit >> 5u) > (bytes - 4u - maskOffset) / 4u || counters > bytes - 80u) return;
	if ((rateWitness.Load(maskOffset + (bit >> 5u) * 4u) & (1u << (bit & 31u))) == 0u) return;
	uint ignored;
	rateWitness.InterlockedAdd(counters, 1u, ignored);
	if (actualRate > 10u)
	{
		rateWitness.InterlockedAdd(counters + 8u, 1u, ignored);
		return;
	}
	const uint allowed = rateWitness.Load(28u);
	if (((0x777u >> actualRate) & 1u) == 0u || (allowed & (1u << actualRate)) == 0u)
	{
		rateWitness.InterlockedAdd(counters + 8u, 1u, ignored);
		return;
	}
	rateWitness.InterlockedAdd(counters + 16u + actualRate * 4u, 1u, ignored);
	if (actualRate != 0u) rateWitness.InterlockedAdd(counters + 4u, 1u, ignored);
}

ConventionalVisibilityOutput main(PSIn input, nointerpolation uint stablePrimitiveId:TEXCOORD6, uint actualRate:SV_ShadingRate)
{
	RecordCenterRate(input, actualRate);
	return TerraDefaultSurfaceEntry(input, stablePrimitiveId);
}
