// One genuine metric capsule per copied parcel: no camera-facing billboard.
#include "WaterStreamCommon.hlsli"
struct WaterEffectDraw {uint count,reserved0,reserved1,reserved2;};
[[vk::push_constant]] ConstantBuffer<WaterEffectDraw> draw;
WaterStreamVertex Pull(uint index,uint row)
{
	WaterStreamVertex v=(WaterStreamVertex)0;v.position=float4(0,0,-1,1);v.row=row;
	WaterEffectSegmentGpu p=effectSegments[row];
	float3 axis=p.headKind.xyz-p.tailRadius.xyz;float spanLength=length(axis);
	axis=spanLength>1e-6?axis/spanLength:float3(0,1,0);
	float3 tangent=normalize(cross(abs(axis.y)<0.9?float3(0,1,0):float3(1,0,0),axis));
	float3 side=cross(axis,tangent);float3 offset;
	if(index==0u){offset=-axis*p.tailRadius.w;v.normal=-axis;}
	else if(index==33u){offset=axis*(spanLength+p.tailRadius.w);v.normal=axis;}
	else
	{
		uint ring=(index-1u)/8u,slice=(index-1u)%8u;float angle=float(slice)*0.7853981633974483;
		float3 radial=cos(angle)*tangent+sin(angle)*side;
		float axial=ring==0u?-0.7071067811865476:(ring==3u?0.7071067811865476:0);
		float radiusFactor=(ring==0u||ring==3u)?0.7071067811865476:1;
		offset=axis*((ring>=2u?spanLength:0)+axial*p.tailRadius.w)+radial*(radiusFactor*p.tailRadius.w);
		v.normal=radial*radiusFactor+axis*axial;
	}
	v.localPosition=p.tailRadius.xyz+offset;
	v.position=mul(effectViews[0].currentRasterViewProjection,float4(v.localPosition,1));
	return v;
}
[outputtopology("triangle")]
[numthreads(32,1,1)]
void main(uint lane:SV_GroupIndex,uint3 group:SV_GroupID,
	out vertices WaterStreamVertex vertices[34],out indices uint3 triangles[64])
{
	uint vc,vs,pc,ps;effectViews.GetDimensions(vc,vs);effectSegments.GetDimensions(pc,ps);
	bool ready=vc==1u&&vs==160u&&ps==96u&&draw.count==pc&&group.x<pc
		&&effectViews[0].extentAndCount.z==pc&&effectViews[0].extentAndCount.w==0u
		&&draw.reserved0==0u&&draw.reserved1==0u&&draw.reserved2==0u;
	if(ready){WaterEffectSegmentGpu p=effectSegments[group.x];ready=all(isfinite(p.tailRadius))&&all(isfinite(p.headKind))
		&&p.tailRadius.w>=1e-5&&p.tailRadius.w<=1&&p.sourceFlags.w==0u;}
	SetMeshOutputCounts(ready?34u:0u,ready?64u:0u);if(!ready)return;
	for(uint v=lane;v<34u;v+=32u)vertices[v]=Pull(v,group.x);
	for(uint t=lane;t<64u;t+=32u)
	{
		if(t<8u){uint s=t;triangles[t]=uint3(0u,1u+(s+1u)%8u,1u+s);}
		else if(t>=56u){uint s=t-56u;triangles[t]=uint3(33u,25u+s,25u+(s+1u)%8u);}
		else {uint q=t-8u,ring=q/16u,s=(q%16u)/2u,a=1u+ring*8u+s,b=1u+ring*8u+(s+1u)%8u;
			triangles[t]=(q%2u)==0u?uint3(a,b,a+8u):uint3(b,b+8u,a+8u);}
	}
}
