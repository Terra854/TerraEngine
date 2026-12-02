// Collect only declared pixels from the real original-pass attachments. No
// CPU positions/heights/normals or visibility mask enter these GPU outputs.
#ifndef WATER_WITNESS_MSAA
#define WATER_WITNESS_MSAA 0
#endif
#if WATER_WITNESS_MSAA
[[vk::binding(0,0)]] Texture2DMS<float4> witnessPosition;
[[vk::binding(1,0)]] Texture2DMS<float4> witnessNormal;
[[vk::binding(2,0)]] Texture2DMS<uint4> witnessRasterFrame;
[[vk::binding(3,0)]] Texture2DMS<float> actualDepth;
[[vk::binding(4,0)]] Texture2DMS<uint4> actualIdentity;
#else
[[vk::binding(0,0)]] Texture2D<float4> witnessPosition;
[[vk::binding(1,0)]] Texture2D<float4> witnessNormal;
[[vk::binding(2,0)]] Texture2D<uint4> witnessRasterFrame;
[[vk::binding(3,0)]] Texture2D<float> actualDepth;
[[vk::binding(4,0)]] Texture2D<uint4> actualIdentity;
#endif
[[vk::binding(5,0)]] StructuredBuffer<uint4> requestedPixels;
struct Record
{
	uint4 location;
	uint4 identity;
	float4 positionNativeDepth;
	float4 normalShaderDepth;
	uint4 rasterFrame;
	uint4 status;
};
[[vk::binding(6,0)]] RWStructuredBuffer<Record> records;
struct Controls {uint2 extent;uint pixelCount;uint samples;uint2 frame;float depthTolerance;uint reserved;};
[[vk::push_constant]] ConstantBuffer<Controls> controls;
[numthreads(1,1,1)]
void main(uint3 tid:SV_DispatchThreadID)
{
	if(controls.pixelCount==0||controls.pixelCount>64||tid.x>=controls.pixelCount||controls.reserved!=0)return;
	// Validate native source dimensions before any Load; CPU metadata cannot
	// turn a mismatched source into a valid GPU observation.
	uint width,height;
#if WATER_WITNESS_MSAA
	uint imageSamples;
	witnessPosition.GetDimensions(width,height,imageSamples);if(any(uint2(width,height)!=controls.extent)||imageSamples!=4)return;
	witnessNormal.GetDimensions(width,height,imageSamples);if(any(uint2(width,height)!=controls.extent)||imageSamples!=4)return;
	witnessRasterFrame.GetDimensions(width,height,imageSamples);if(any(uint2(width,height)!=controls.extent)||imageSamples!=4)return;
	actualDepth.GetDimensions(width,height,imageSamples);if(any(uint2(width,height)!=controls.extent)||imageSamples!=4)return;
	actualIdentity.GetDimensions(width,height,imageSamples);if(any(uint2(width,height)!=controls.extent)||imageSamples!=4)return;
#else
	witnessPosition.GetDimensions(width,height);if(any(uint2(width,height)!=controls.extent))return;
	witnessNormal.GetDimensions(width,height);if(any(uint2(width,height)!=controls.extent))return;
	witnessRasterFrame.GetDimensions(width,height);if(any(uint2(width,height)!=controls.extent))return;
	actualDepth.GetDimensions(width,height);if(any(uint2(width,height)!=controls.extent))return;
	actualIdentity.GetDimensions(width,height);if(any(uint2(width,height)!=controls.extent))return;
#endif
	uint n,stride;requestedPixels.GetDimensions(n,stride);if(n!=controls.pixelCount||stride!=16)return;
	uint outputCount,outputStride;records.GetDimensions(outputCount,outputStride);if(outputStride!=96||outputCount!=n*controls.samples)return;
	uint4 requested=requestedPixels[tid.x];uint2 pixel=requested.xy;if(any(pixel>=controls.extent)||any(requested.zw!=0))return;
#if WATER_WITNESS_MSAA
	if(controls.samples!=4)return;
#else
	if(controls.samples!=1)return;
#endif
	[loop]for(uint sample=0;sample<controls.samples;++sample)
	{
#if WATER_WITNESS_MSAA
		float4 p=witnessPosition.Load(pixel,sample),normal=witnessNormal.Load(pixel,sample);
		uint4 raster=witnessRasterFrame.Load(pixel,sample),identity=actualIdentity.Load(pixel,sample);float depth=actualDepth.Load(pixel,sample);
#else
		float4 p=witnessPosition.Load(int3(pixel,0)),normal=witnessNormal.Load(int3(pixel,0));
		uint4 raster=witnessRasterFrame.Load(int3(pixel,0)),identity=actualIdentity.Load(int3(pixel,0));float depth=actualDepth.Load(int3(pixel,0));
#endif
		float2 xy=asfloat(raster.xy);uint flags=0;
		if((identity.y&0x80000000u)!=0u&&(identity.y&0x7fffffffu)!=0u&&identity.w==0x57415452u)flags|=1u;
		if(all(isfinite(p))&&all(isfinite(normal))&&isfinite(depth)&&depth>=0&&depth<=1)flags|=2u;
		if(all(raster.zw==controls.frame))flags|=4u;
		if(isfinite(depth)&&isfinite(p.w)&&abs(depth-p.w)<=controls.depthTolerance)flags|=8u;
		if(normal.w==float(sample))flags|=16u;
		float lengthSquared=dot(normal.xyz,normal.xyz);if(isfinite(lengthSquared)&&abs(lengthSquared-1)<.001)flags|=32u;
		if(all(isfinite(xy))&&all(xy>=float2(pixel))&&all(xy<=float2(pixel)+1))flags|=64u;
		Record row;row.location=uint4(pixel,sample,flags);row.identity=identity;
		row.positionNativeDepth=float4(p.xyz,depth);row.normalShaderDepth=float4(normal.xyz,p.w);row.rasterFrame=raster;
		row.status=uint4(asuint(normal.w),controls.samples,0x57444e31u,0);records[tid.x*controls.samples+sample]=row;
	}
}
