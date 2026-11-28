// One invocation owns one rate tile. Private per-view descriptors never alias
// another camera or update a descriptor already borrowed by recorded commands.
[[vk::binding(0,0)]] Texture2D<float4> resolvedSceneColor;
[[vk::binding(1,0),vk::image_format("r8ui")]] RWTexture2D<uint> rateImage;
struct RateConstants
{
	uint2 rasterExtent;
	uint2 tileSize;
	uint2 rateExtent;
	uint allowedCodeMask;
	uint reserved;
};
[[vk::push_constant]] ConstantBuffer<RateConstants> config;

// Separate entry has no static sampled-image access. The first scene image
// need not have any initialized contents/layout when the rate map is seeded.
[numthreads(8,8,1)]
void SeedFine(uint3 tid:SV_DispatchThreadID)
{
	uint2 extent; rateImage.GetDimensions(extent.x,extent.y);
	if(all(tid.xy<extent)) rateImage[tid.xy]=0u;
}
uint PickRate(float variation)
{
	uint best=0u,bestArea=1u,bestAspect=0u;
	if(!isfinite(variation)||variation>=0.1f)return best;
	const uint maxArea=variation<0.02f?16u:4u;
	// Bit positions are actual Vulkan rate codes, not a requested maximum.
	// The device/sample-qualified mask always includes fine code0.
	for(uint code=1u;code<=10u;++code)
	{
		if((config.allowedCodeMask&(1u<<code))==0u)continue;
		const uint vertical=code&3u,horizontal=(code>>2u)&3u;
		const uint area=(1u<<vertical)*(1u<<horizontal);
		const uint aspect=vertical>horizontal?vertical-horizontal:horizontal-vertical;
		// At equal area prefer an isotropic footprint, when actually supported.
		if(area<=maxArea&&(area>bestArea||(area==bestArea&&aspect<bestAspect))){best=code;bestArea=area;bestAspect=aspect;}
	}
	return best;
}
[numthreads(8,8,1)]
void main(uint3 tid:SV_DispatchThreadID)
{
	uint2 extent; rateImage.GetDimensions(extent.x,extent.y);
	if(any(tid.xy>=extent))return;
	uint2 source;resolvedSceneColor.GetDimensions(source.x,source.y);
	if(any(source!=config.rasterExtent)||any(extent!=config.rateExtent)||any(config.tileSize==0u)
		||config.reserved!=0u||(config.allowedCodeMask&1u)==0u){rateImage[tid.xy]=0u;return;}
	const uint2 start=tid.xy*config.tileSize;
	float3 minimum=0,maximum=0;bool haveSample=false,finite=true;
	// Inspect every real pixel, including odd partial tiles. A stride2 scan can
	// miss a one-pixel foreground feature and incorrectly coarse-shade its tile.
	for(uint y=0u;y<config.tileSize.y;++y)for(uint x=0u;x<config.tileSize.x;++x)
	{
		const uint2 p=start+uint2(x,y);if(any(p>=source))continue;
		const float4 color=resolvedSceneColor.Load(int3(p,0));
		if(!all(isfinite(color))){finite=false;continue;}
		if(!haveSample){minimum=maximum=color.rgb;haveSample=true;}
		else{minimum=min(minimum,color.rgb);maximum=max(maximum,color.rgb);}
	}
	rateImage[tid.xy]=haveSample&&finite?PickRate(length(maximum-minimum)):0u;
}
