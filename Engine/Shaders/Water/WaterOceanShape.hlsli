// Optional native Ocean shape family. Legacy shaders do not include this file.
#ifndef WATER_OCEAN_SHAPE
#define WATER_OCEAN_SHAPE
#ifndef TERRAENGINE_WATER_OCEAN_RECTANGLES
#define TERRAENGINE_WATER_OCEAN_RECTANGLES 0
#endif
#if TERRAENGINE_WATER_OCEAN_RECTANGLES
[[vk::constant_id(27041)]] const uint waterOceanShapeAbi=0x4f434e32u;
#else
[[vk::constant_id(27041)]] const uint waterOceanShapeAbi=0x4f434e31u;
#endif
bool OceanShapeMarkerValid()
{
#if TERRAENGINE_WATER_OCEAN_RECTANGLES
	return waterOceanShapeAbi==0x4f434e32u;
#else
	return waterOceanShapeAbi==0x4f434e31u;
#endif
}
bool OceanPointInRectangle(float2 p,float4 rectangle)
{
	// CPU admission qualifies these exact frame-relative rectangle values;
	// inclusive bounds preserve the same dry-edge policy as gameplay.
	return all(p>=rectangle.xy)&&all(p<=rectangle.zw);
}
bool OceanRayRectangle(float2 origin,float2 direction,float4 rectangle,inout float begin,inout float end)
{
	[unroll] for(uint axis=0;axis<2;++axis)
	{
		if(direction[axis]==0) {if(origin[axis]<rectangle[axis]||origin[axis]>rectangle[axis+2])return false;}
		else {float a=(rectangle[axis]-origin[axis])/direction[axis],b=(rectangle[axis+2]-origin[axis])/direction[axis];begin=max(begin,min(a,b));end=min(end,max(a,b));}
	}
	return end>begin;
}
#if TERRAENGINE_WATER_OCEAN_RECTANGLES
float OceanUnionWetLength(float2 origin,float2 direction,float begin,float end,float4 rectangles[8],uint count)
{
	// Eight bounded intervals. Sorting and merging handles overlapping/nested
	// islands once; summing finite polygon winding would double-count them.
	float2 intervals[8];uint valid=0;
	[loop]for(uint i=0;i<count;++i){float a=begin,b=end;if(OceanRayRectangle(origin,direction,rectangles[i],a,b)){intervals[valid++]=float2(a,b);}}
	[loop]for(uint i=1;i<valid;++i){float2 item=intervals[i];uint j=i;[loop]while(j>0&&intervals[j-1].x>item.x){intervals[j]=intervals[j-1];--j;}intervals[j]=item;}
	float dry=0;if(valid>0){float a=intervals[0].x,b=intervals[0].y;[loop]for(uint i=1;i<valid;++i){if(intervals[i].x<=b)b=max(b,intervals[i].y);else{dry+=b-a;a=intervals[i].x;b=intervals[i].y;}}dry+=b-a;}
	return clamp(end-begin-dry,0,end-begin);
}
#endif
#endif
