// Testing-only observation of the ordinary output-resolution UI surface.
// Keep texture, vertex color and alpha behavior from the production UI shader.
#define PSMain TerraUiSurfaceEntry
#include "../../UI/UI_Static.hlsl"
#undef PSMain

[[vk::binding(0, 2)]] RWByteAddressBuffer rateWitness;

float4 PSMain(PSInput input, uint actualRate : SV_ShadingRate) : SV_Target0
{
	uint bytes;
	rateWitness.GetDimensions(bytes);
	if (bytes >= 160u && all(isfinite(input.position.xy)))
	{
		const uint2 extent = rateWitness.Load2(8u);
		const int2 pixel = int2(floor(input.position.xy));
		if (all(pixel >= 0) && all(uint2(pixel) < extent))
		{
			const uint maskOffset = rateWitness.Load(32u);
			const uint counters = rateWitness.Load(36u);
			const uint bit = uint(pixel.y) * extent.x + uint(pixel.x);
			// The CPU independently admits the fixed marker mask and exact
			// command owner. Bounds remain checked before any private access.
			if (maskOffset <= bytes - 4u && counters <= bytes - 80u
				&& (bit >> 5u) <= (bytes - 4u - maskOffset) / 4u)
			{
				if ((rateWitness.Load(maskOffset + (bit >> 5u) * 4u) & (1u << (bit & 31u))) != 0u)
				{
					uint ignored;
					rateWitness.InterlockedAdd(counters, 1u, ignored);
					// HUD requires actual 1x1. Preserve unexpected/illegal rate
					// counts instead of silently classifying those samples as fine.
					const uint allowed = rateWitness.Load(28u);
					if (actualRate > 10u || ((0x777u >> actualRate) & 1u) == 0u
						|| (allowed & (1u << actualRate)) == 0u)
						rateWitness.InterlockedAdd(counters + 8u, 1u, ignored);
					else
					{
						rateWitness.InterlockedAdd(counters + 16u + actualRate * 4u, 1u, ignored);
						if (actualRate != 0u) rateWitness.InterlockedAdd(counters + 4u, 1u, ignored);
					}
				}
			}
		}
	}
	return TerraUiSurfaceEntry(input);
}
