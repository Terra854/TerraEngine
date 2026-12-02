// Optional renderer-owned sidecar. Bind only an exact same-command/frame
// normalized native mask; a CPU flag is never proof that fragments executed.
[[vk::binding(7,0)]] Texture2D<uint> waterHistoryCoverage;
bool WaterHistoryBlocksValue(uint value)
{
	uint current=value&15u,previous=(value>>4)&15u;
	uint allSamples=(1u<<temporal.reserved0)-1u;
	bool covered=(current|previous)!=0;
	bool invalid=(value&~0xf83f1fffu)!=0||((current|previous)&~allSamples)!=0
		||(covered&&(value&0x00001f00u)==0)||(!covered&&value!=0);
	bool mixed=temporal.reserved0==4&&((current!=0&&current!=allSamples)||(previous!=0&&previous!=allSamples)||current!=previous);
	return invalid||(value&((1u<<27)|(1u<<31)))!=0||current!=previous||mixed
		||(value&0x003f0000u)!=0||(value&0x00001e00u)!=0;
}
bool WaterHistoryBlocksFootprint(float2 rasterUV,uint2 extent)
{
	uint width,height;waterHistoryCoverage.GetDimensions(width,height);
	if(any(uint2(width,height)!=extent)||(temporal.reserved0!=1&&temporal.reserved0!=4)||temporal.reserved1!=1)return true;
	float2 grid=saturate(rasterUV)*float2(extent)-.5;int2 base=int2(floor(grid));float2 fraction=frac(grid);
	for(uint y=0;y<2;++y)for(uint x=0;x<2;++x){float weight=(x==0?1-fraction.x:fraction.x)*(y==0?1-fraction.y:fraction.y);
		if(weight>0&&WaterHistoryBlocksValue(waterHistoryCoverage.Load(int3(clamp(base+int2(x,y),int2(0,0),int2(extent)-1),0))))return true;}
	return false;
}
