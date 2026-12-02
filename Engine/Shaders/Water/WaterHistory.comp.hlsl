// Normalize actual per-sample coverage after both depth-tested native draws.
// Keep raw bits for readback; never alter ordinary sample-zero depth/motion.
[[vk::binding(0,0),vk::image_format("r32ui")]] RWTexture2D<uint> waterCoverage;
struct WaterHistoryConstants {uint2 extent;uint samples;uint reserved;};
[[vk::push_constant]] ConstantBuffer<WaterHistoryConstants> history;
[numthreads(8,8,1)]
void main(uint3 tid:SV_DispatchThreadID)
{
	uint width,height;waterCoverage.GetDimensions(width,height);uint2 pixel=tid.xy;
	if(any(pixel>=uint2(width,height)))return;
	if(any(history.extent!=uint2(width,height))||history.reserved!=0||(history.samples!=1&&history.samples!=4)){waterCoverage[pixel]|=(1u<<27)|(1u<<31);return;}
	uint value=waterCoverage[pixel],allSamples=(1u<<history.samples)-1u;
	uint current=value&15u,previous=(value>>4)&15u;
	// Unknown producers and impossible lanes remain explicit invalid metadata.
	const uint classes=0x00001f00u,reasons=0x003f0000u;
	bool covered=(current|previous)!=0;
	bool invalid=((current|previous)&~allSamples)!=0||(value&~(255u|classes|reasons))!=0
		||(covered&&(value&classes)==0)||(!covered&&value!=0);
	bool vacated=(previous&~current)!=0,newCoverage=(current&~previous)!=0;
	bool mixed=history.samples==4&&((current!=0&&current!=allSamples)||(previous!=0&&previous!=allSamples)||current!=previous);
	bool reactive=(value&reasons)!=0||(value&(classes&~(1u<<8)))!=0;
	if(invalid)value|=1u<<27;if(newCoverage)value|=1u<<28;if(mixed)value|=1u<<29;if(vacated)value|=1u<<30;
	if(invalid||vacated||newCoverage||mixed||reactive)value|=1u<<31;
	waterCoverage[pixel]=value;
}
