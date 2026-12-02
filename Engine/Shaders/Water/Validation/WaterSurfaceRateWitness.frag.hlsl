// Testing-only surface wrapper. Keep the actual Water output and discards.
#define main TerraWaterSurfaceEntry
#include "../WaterSurface.frag.hlsl"
#undef main
// Exactly GameViewRateWitnessProtocol.h: immutable header/mask and GPU counters.
[[vk::binding(0,2)]] RWByteAddressBuffer waterRateWitness;
void RecordWaterRate(WaterSurfaceVertex input,uint actualRate)
{
 uint bytes;waterRateWitness.GetDimensions(bytes);
 if(bytes<160u || waterRateWitness.Load(0)!=0x56525357u || waterRateWitness.Load(4)!=1u
  || waterRateWitness.Load(40)!=bytes || !all(isfinite(input.position.xy))) return;
 const uint2 extent=waterRateWitness.Load2(8u);
 const int2 pixel=int2(floor(input.position.xy));
 if(any(pixel<0) || any(uint2(pixel)>=extent)) return;
 uint count,stride;waterViews.GetDimensions(count,stride);if(count!=1u || stride!=256u) return;
 const MotionViewData view=waterViews[0].motion;
 if(any(view.extents.xy!=extent) || any(view.recordingTokens.xy!=waterRateWitness.Load2(56u))) return;
 waterBodies.GetDimensions(count,stride);if(input.bodyRow>=count || stride!=96u) return;
 const uint4 identity=waterBodies[input.bodyRow].nativeIdentity;
 if(identity.y!=waterRateWitness.Load(20u) || (identity.y&0x80000000u)==0u || identity.w!=0x57415452u) return;
 const uint offset=waterRateWitness.Load(32u),counters=waterRateWitness.Load(36u);
 const uint bit=uint(pixel.y)*extent.x+uint(pixel.x);
 if(offset>bytes-4u || (bit>>5u)>(bytes-4u-offset)/4u || counters>bytes-80u) return;
 if((waterRateWitness.Load(offset+(bit>>5u)*4u)&(1u<<(bit&31u)))==0u) return;
 uint ignored;waterRateWitness.InterlockedAdd(counters,1u,ignored);
 const uint allowed=waterRateWitness.Load(28u);
 if(actualRate>10u) {waterRateWitness.InterlockedAdd(counters+8u,1u,ignored);return;}
 if(((0x777u>>actualRate)&1u)==0u || (allowed&(1u<<actualRate))==0u)
 {waterRateWitness.InterlockedAdd(counters+8u,1u,ignored);return;}
 waterRateWitness.InterlockedAdd(counters+16u+actualRate*4u,1u,ignored);
 if(actualRate!=0u) waterRateWitness.InterlockedAdd(counters+4u,1u,ignored);
}
WaterColorOutput main(WaterSurfaceVertex input,uint actualRate:SV_ShadingRate)
{
 // Run the real surface first: an original discard cannot count as Water.
 WaterColorOutput result=TerraWaterSurfaceEntry(input);
 RecordWaterRate(input,actualRate);return result;
}
