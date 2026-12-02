// Private optics ABI v1. All addresses/inputs come from a retained native
// Water frame; no final color or Water depth attachment is sampled here.
#ifndef TERRA_WATER_SURFACE_OPTICS
#define TERRA_WATER_SURFACE_OPTICS
#include "WaterOpticsSky.hlsli"
#include "WaterSurfaceSample.hlsli"
#if TERRAENGINE_WATER_OCEAN_SHAPES
#include "WaterOceanShape.hlsli"
#endif
[[vk::binding(2,1)]] ByteAddressBuffer opticalData;
[[vk::binding(3,1)]] Texture2D<float4> opticalReceiverNormals;
[[vk::binding(4,1)]] Texture2D<float4> opticalEnvironment;
[[vk::binding(5,1)]] SamplerState opticalEnvironmentSampler;
struct OpticalBody {float4 response,underwaterVisibility,levelDepth;uint4 edges;};
OpticalBody ReadOpticalBody(uint row)
{
	uint4 offsets=opticalData.Load4(112);uint address=offsets.y+row*64u;OpticalBody b;
	b.response=asfloat(opticalData.Load4(address));b.underwaterVisibility=asfloat(opticalData.Load4(address+16));
	b.levelDepth=asfloat(opticalData.Load4(address+32));b.edges=opticalData.Load4(address+48);return b;
}
float3 OpticalCamera() {return asfloat(opticalData.Load4(0)).xyz;}
float4 OpticalEdge(uint i) {return asfloat(opticalData.Load4(opticalData.Load(120)+i*16u));}
float OpticalCross(float2 a,float2 b) {return a.x*b.y-a.y*b.x;}
float OpticalWet(float2 p,OpticalBody body)
{
#if TERRAENGINE_WATER_OCEAN_SHAPES
	if(body.edges.z!=0u){if(!OceanShapeMarkerValid())return 0;if(body.edges.z==1u)return 1;
#if TERRAENGINE_WATER_OCEAN_RECTANGLES
		if(body.edges.z!=2u||body.edges.y>8u)return 0;[loop]for(uint r=0;r<body.edges.y;++r)if(OceanPointInRectangle(p,OpticalEdge(body.edges.x+r)))return 0;return 1;
#else
		return 0;
#endif
	}
#endif
	float winding=0;
	[loop] for(uint i=0;i<body.edges.y;++i) {float4 edge=OpticalEdge(body.edges.x+i);float2 a=edge.xy,b=edge.zw;
		if(a.y<=p.y&&b.y>p.y&&OpticalCross(b-a,p-a)>0)winding+=1;
		if(a.y>p.y&&b.y<=p.y&&OpticalCross(b-a,p-a)<0)winding-=1;
	}return saturate(winding);
}
float OpticalExitDistance(float3 origin,float3 direction,OpticalBody body,float limit)
{
	float result=limit;
#if TERRAENGINE_WATER_OCEAN_SHAPES
	if(body.edges.z!=0u){if(!OceanShapeMarkerValid())return 0;if(direction.y< -1e-7)result=min(result,(body.levelDepth.z-origin.y)/direction.y);
		if(body.edges.z==1u)return max(result,0);
#if TERRAENGINE_WATER_OCEAN_RECTANGLES
		if(body.edges.z!=2u||body.edges.y>8u)return 0;[loop]for(uint r=0;r<body.edges.y;++r){float a=0,b=result;if(OceanRayRectangle(origin.xz,direction.xz,OpticalEdge(body.edges.x+r),a,b))result=min(result,a);}return max(result,0);
#else
		return 0;
#endif
	}
#endif
	if(direction.y< -1e-7)result=min(result,(body.levelDepth.x-body.levelDepth.y-origin.y)/direction.y);
	[loop] for(uint i=0;i<body.edges.y;++i){float4 edge=OpticalEdge(body.edges.x+i);float2 a=edge.xy-origin.xz,e=edge.zw-edge.xy;
		float denominator=OpticalCross(direction.xz,e);if(abs(denominator)<1e-9)continue;
		float t=OpticalCross(a,e)/denominator,u=OpticalCross(a,direction.xz)/denominator;
		if(t>0.001&&u>=0&&u<=1)result=min(result,t);
	}return max(result,0);
}
#if TERRAENGINE_WATER_OCEAN_SHAPES
float OpticalOceanPathLength(float3 origin,float3 direction,float limit,OpticalBody body)
{
	float begin=0,end=max(limit,0),bottom=body.levelDepth.z;
	if(direction.y==0){if(origin.y<bottom)return 0;}else{float hit=(bottom-origin.y)/direction.y;if(direction.y<0)end=min(end,hit);else begin=max(begin,hit);}
	if(end<=begin)return 0;if(body.edges.z==1u)return end-begin;
#if TERRAENGINE_WATER_OCEAN_RECTANGLES
	if(body.edges.z!=2u||body.edges.y>8u)return 0;float4 rectangles[8];[loop]for(uint i=0;i<body.edges.y;++i)rectangles[i]=OpticalEdge(body.edges.x+i);return OceanUnionWetLength(origin.xz,direction.xz,begin,end,rectangles,body.edges.y);
#else
	return 0;
#endif
}
#endif
// Reconstruct the receiver on the ray's continuous screen coordinate. Loading
// one texel and unprojecting its CENTER puts it on a different camera ray;
// comparing radial distances then alternates hits/misses on an aligned floor.
bool OpticalReconstruct(WaterViewGpu view,float2 uv,out float3 worldPosition,out float depth,out float depthError,out float footprint)
{
	uint w,h;opaqueDepth.GetDimensions(w,h);worldPosition=0;depth=0;depthError=0;footprint=0;
	if(w<2||h<2||any(uv<0)||any(uv>=1))return false;
	float2 raster=uv*float2(w,h)-.5;int2 base=clamp(int2(floor(raster)),0,int2(w-2,h-2));float2 f=raster-float2(base);
	float4 d=float4(opaqueDepth.Load(int3(base,0)),opaqueDepth.Load(int3(base+int2(1,0),0)),
		opaqueDepth.Load(int3(base+int2(0,1),0)),opaqueDepth.Load(int3(base+1,0)));
	if(!all(isfinite(d))||any(d<0)||any(d>=.9999999))return false;
	float4 ulp=asfloat(asuint(d)+1u)-d;depthError=max(8*max(max(ulp.x,ulp.y),max(ulp.z,ulp.w)),1e-8);
	// NDC depth is affine across a planar rasterized triangle. Refuse a mixed
	// footprint at a silhouette instead of filtering foreground into the floor.
	if(abs(d.w-d.y-d.z+d.x)>depthError)return false;
	float4 x=float4(view.inverseCurrentRasterViewProjection[0][0],view.inverseCurrentRasterViewProjection[1][0],view.inverseCurrentRasterViewProjection[2][0],view.inverseCurrentRasterViewProjection[3][0])*(2.0/w);
	float4 y=float4(view.inverseCurrentRasterViewProjection[0][1],view.inverseCurrentRasterViewProjection[1][1],view.inverseCurrentRasterViewProjection[2][1],view.inverseCurrentRasterViewProjection[3][1])*(2.0/h);
	float4 z=float4(view.inverseCurrentRasterViewProjection[0][2],view.inverseCurrentRasterViewProjection[1][2],view.inverseCurrentRasterViewProjection[2][2],view.inverseCurrentRasterViewProjection[3][2]);
	float4 a=mul(view.inverseCurrentRasterViewProjection,float4((float2(base)+.5)/float2(w,h)*2-1,d.x,1));
	float4 b=a+x+z*(d.y-d.x),c=a+y+z*(d.z-d.x),e=a+x+y+z*(d.w-d.x),nx=a+x,ny=a+y;
	if(!all(isfinite(a))||!all(isfinite(b))||!all(isfinite(c))||!all(isfinite(e))||min(min(abs(a.w),abs(b.w)),min(abs(c.w),abs(e.w)))<1e-7||abs(nx.w)<1e-7||abs(ny.w)<1e-7)return false;
	float3 p=a.xyz/a.w,q=b.xyz/b.w,r=c.xyz/c.w,t=e.xyz/e.w;
	float nominal=max(length(nx.xyz/nx.w-p),length(ny.xyz/ny.w-p));
	footprint=max(max(length(q-p),length(r-p)),max(length(t-q),length(t-r)));
	// Even an accidentally affine depth step cannot bridge an unrelated object:
	// receiver continuity is bounded by its actual projected pixel footprint.
	if(!isfinite(footprint)||!isfinite(nominal)||nominal<=0||footprint>8*nominal)return false;
	depth=lerp(lerp(d.x,d.y,f.x),lerp(d.z,d.w,f.x),f.y);
	float4 position=a+x*f.x+y*f.y+z*(depth-d.x);
	if(!all(isfinite(position))||abs(position.w)<1e-7||depth<0||depth>=.9999999)return false;
	worldPosition=position.xyz/position.w;return all(isfinite(worldPosition));
}
float3 OpticalColor(float2 uv,float roughness)
{
	uint w,h;opaqueColor.GetDimensions(w,h);float2 pixel=uv*float2(w,h)-.5;int2 base=int2(floor(pixel));float2 f=frac(pixel);
	int2 hi=int2(w-1,h-1);float3 a=opaqueColor.Load(int3(clamp(base,0,hi),0)).rgb;
	float3 b=opaqueColor.Load(int3(clamp(base+int2(1,0),0,hi),0)).rgb,c=opaqueColor.Load(int3(clamp(base+int2(0,1),0,hi),0)).rgb;
	float3 d=opaqueColor.Load(int3(clamp(base+1,0,hi),0)).rgb;float3 color=lerp(lerp(a,b,f.x),lerp(c,d,f.x),f.y);
	if(roughness>0) {int radius=int(ceil(roughness*roughness*8));
		color=(color*4+opaqueColor.Load(int3(clamp(base+int2(radius,0),0,hi),0)).rgb+opaqueColor.Load(int3(clamp(base-int2(radius,0),0,hi),0)).rgb
			+opaqueColor.Load(int3(clamp(base+int2(0,radius),0,hi),0)).rgb+opaqueColor.Load(int3(clamp(base-int2(0,radius),0,hi),0)).rgb)/8;
	}return max(color,0);
}
// Ordinary marching needs only source device depth. Do not reconstruct a
// different texel-center world ray or multiply footprint work at every step.
bool OpticalDepth(float2 uv,out float depth)
{
	uint w,h;opaqueDepth.GetDimensions(w,h);depth=0;if(w==0||h==0||any(uv<0)||any(uv>=1))return false;
	depth=opaqueDepth.Load(int3(min(uint2(uv*float2(w,h)),uint2(w-1,h-1)),0));
	return isfinite(depth)&&depth>=0&&depth<.9999999;
}
bool OpticalTrace(WaterViewGpu view,float3 origin,float3 direction,float maximum,uint steps,bool inclusiveTerminal,out float2 hitUv,out float3 hitPoint)
{
	hitUv=0;hitPoint=0;float previousT=0;
	[loop] for(uint i=0;i<steps;++i) {
		float t=max(.002,maximum*pow(float(i+1)/steps,2));if(t>maximum)break;float3 ray=origin+direction*t;
		float4 clip=mul(view.motion.currentRasterViewProjection,float4(ray,1));if(clip.w<=0)break;
		float2 uv=clip.xy/clip.w*.5+.5;if(any(uv<0)||any(uv>=1))break;float3 scene;float depth,error,footprint;
		bool last=inclusiveTerminal&&i+1==steps;
		bool valid;[branch]if(last)valid=OpticalReconstruct(view,uv,scene,depth,error,footprint);else valid=OpticalDepth(uv,depth);
		if(!valid){previousT=t;continue;}
		float delta=clip.z/clip.w-depth;
		// The wet-clipped endpoint is inclusive. A receiver exactly on the true
		// bottom need not lie BEHIND it to count; only bounded depth roundoff on
		// an already continuous footprint qualifies this last refraction sample.
		bool terminal=last&&delta<0&&delta>=-error;
		if(delta>=0||terminal) {
			float lo=previousT,hi=t;
			if(!terminal) [unroll]for(uint j=0;j<5;++j){float m=(lo+hi)*.5;float3 q=origin+direction*m;float4 c=mul(view.motion.currentRasterViewProjection,float4(q,1));
				float2 probe=c.xy/c.w*.5+.5;float z;if(!OpticalDepth(probe,z)||c.z/c.w<z)lo=m;else hi=m;
			}
			float3 q=origin+direction*hi;float4 c=mul(view.motion.currentRasterViewProjection,float4(q,1));hitUv=c.xy/c.w*.5+.5;
			if(!OpticalReconstruct(view,hitUv,hitPoint,depth,error,footprint))return false;
			// Reject a different receiver reached across a silhouette during refine.
			// No ray is extended beyond its authored wet boundary or step budget.
			return length(q-hitPoint)<=footprint+(terminal?0:hi-lo)+1e-5;
		}previousT=t;
	}return false;
}
float3 OpticalEnvironment(float3 direction,float roughness)
{
	uint flags=opticalData.Load(136);if((flags&2u)==0u||(flags&4u)!=0u)return 0;
	OpticalSkySettings settings;settings.horizonTintIntensity=asfloat(opticalData.Load4(48));settings.zenithTintExposure=asfloat(opticalData.Load4(64));
	settings.groundTintPadding=asfloat(opticalData.Load4(80));settings.sunDirection=asfloat(opticalData.Load4(96));
	float3 sunDirection=normalize(settings.sunDirection.xyz);float skyVisibility=OpticalSkyGetSkyVisibility(sunDirection.y),radiance=0;
	float3 color;
	if((flags&1u)!=0u){float angle=settings.groundTintPadding.w,s=sin(angle),c=cos(angle);float3 rotated=normalize(float3(direction.x*c+direction.z*s,direction.y,-direction.x*s+direction.z*c));
		uint w,h,levels;opticalEnvironment.GetDimensions(0,w,h,levels);float2 uv=float2(atan2(rotated.x,-rotated.z)/6.28318530718+.5,acos(clamp(rotated.y,-1,1))/3.14159265359);
		float3 sampled=opticalEnvironment.SampleLevel(opticalEnvironmentSampler,uv,roughness*max(float(levels)-1,0)).rgb;
		float daylight=OpticalSkyGetSunDaylight(sunDirection.y),twilight=OpticalSkyGetSunTwilight(sunDirection.y);
		float3 sunTint=lerp(float3(.02,.02,.03),1,daylight)+float3(.42,.16,.05)*twilight;color=sampled*sunTint*skyVisibility;
	}else color=OpticalSkyBuildFallbackGradient(direction,sunDirection,settings)*skyVisibility;
	color+=OpticalSkyBuildSunContribution(direction,settings);color*=settings.horizonTintIntensity.w;
	// Engine Sky exposure is a linear response parameter, not EV compensation.
	return max(1-exp(-max(color,0)*settings.zenithTintExposure.w),0);
}
float OpticalCaustic(float3 p,float3 normal,float3 receiver,float3 receiverNormal,float eta,float strength)
{
	float4 light=asfloat(opticalData.Load4(16));float3 energy=asfloat(opticalData.Load4(32)).rgb;
	if(strength<=0||max(max(energy.x,energy.y),energy.z)<=0||light.w<=0)return 1;
	float3 incoming=normalize(light.xyz),tx=refract(incoming,normal,eta);
	float denominator=dot(tx,receiverNormal);if(abs(denominator)<1e-5)return 1;
	float3 dpdx=ddx(p),dpdy=ddy(p),dndx=ddx(normal),dndy=ddy(normal);
	float3 directions[3]={tx,refract(incoming,normalize(normal+dndx),eta),refract(incoming,normalize(normal+dndy),eta)};
	float3 origins[3]={p,p+dpdx,p+dpdy},projected[3],flat[3];
	float3 flatDirection=refract(incoming,float3(0,1,0),eta);
	[unroll]for(uint i=0;i<3;++i){float a=dot(directions[i],receiverNormal),b=dot(flatDirection,receiverNormal);if(abs(a)<1e-5||abs(b)<1e-5)return 1;
		projected[i]=origins[i]+directions[i]*dot(receiver-origins[i],receiverNormal)/a;
		flat[i]=origins[i]+flatDirection*dot(receiver-origins[i],receiverNormal)/b;
	}
	float area=length(cross(projected[1]-projected[0],projected[2]-projected[0]));
	float reference=length(cross(flat[1]-flat[0],flat[2]-flat[0]));if(area<1e-8||reference<1e-8)return 1;
	// A flat undisturbed surface has area==reference and exactly neutral gain.
	float gain=clamp(reference/area,.25,4);float illumination=saturate(max(max(energy.x,energy.y),energy.z)*light.w);return max(0,1+strength*illumination*(gain-1));
}
float3 EvaluateWaterOptics(WaterViewGpu view,WaterBodyGpu body,WaterSurfaceVertex input)
{
	if(body.scatterAndOpacity.a<=0)return opaqueColor.Load(int3(uint2(input.position.xy),0)).rgb;
	uint bytes;opticalData.GetDimensions(bytes);if(bytes<144)return 0;uint4 offsets=opticalData.Load4(112),options=opticalData.Load4(128);
	if(options.w!=1u||input.bodyRow>=offsets.x||offsets.y+offsets.x*64u>bytes||offsets.z+offsets.w*16u>bytes)return 0;
	OpticalBody controls=ReadOpticalBody(input.bodyRow);if(controls.edges.x>offsets.w||controls.edges.y>offsets.w-controls.edges.x)return 0;float3 camera=OpticalCamera(),incident=normalize(input.currentLocal-camera);
	// Vertex gradients are evaluated by the exact CPU stencil used by gameplay.
	// Raster interpolation is the chosen clipped-mesh approximation between
	// vertices; never replace it with a separately invented shoreline stencil.
#if WATER_SPILL_NORMALS
	float3 normal=normalize(float3(-input.surfaceGradient.x,1,-input.surfaceGradient.y));
#if WATER_SPILL_NORMALS
	// All corners in a real triangle have the same kind. A threshold keeps
	// that interpolated constant robust while xyz remains smoothly varying.
	if(input.fullNormal.w>0.5f) {float lengthSquared=dot(input.fullNormal.xyz,input.fullNormal.xyz);if(!all(isfinite(input.fullNormal))||lengthSquared<1e-6)discard;normal=input.fullNormal.xyz*rsqrt(lengthSquared);}
#endif
#else
	float3 normal=WaterSurfaceUpNormal(input);
#endif
	bool below=dot(incident,normal)>0;float3 n=below?-normal:normal;float eta=below?body.absorptionAndIor.w:1/body.absorptionAndIor.w;
	float cosine=saturate(dot(-incident,n)),r0=pow((body.absorptionAndIor.w-1)/(body.absorptionAndIor.w+1),2);
	float opacity=saturate(body.scatterAndOpacity.a);float fresnel=(r0+(1-r0)*pow(1-cosine,5))*controls.response.y*opacity;
	float3 transmitted=refract(incident,n,eta);bool totalInternal=dot(transmitted,transmitted)<1e-8;if(totalInternal)fresnel=1;
	transmitted=totalInternal?incident:normalize(lerp(incident,transmitted,controls.response.z*opacity));float maximum=asfloat(opticalData.Load4(0)).w;
	if(!below)maximum=OpticalExitDistance(input.currentLocal+transmitted*.002,transmitted,controls,maximum);
	float2 uv;float3 receiver;bool hit=!totalInternal&&OpticalTrace(view,input.currentLocal+transmitted*.002,transmitted,maximum,min(options.y,64u),!below,uv,receiver);
	float3 background=hit?OpticalColor(uv,0):(below?OpticalEnvironment(transmitted,0):body.scatterAndOpacity.rgb);
	float distance=below?length(input.currentLocal-camera):(hit?min(length(receiver-input.currentLocal),maximum):maximum);
	#if TERRAENGINE_WATER_OCEAN_SHAPES
	if(below&&controls.edges.z!=0u)distance=OpticalOceanPathLength(camera,incident,distance,controls);
#endif
	float3 sigma=max(body.absorptionAndIor.rgb,0)+(below?1/max(controls.underwaterVisibility.w,.01):0);
	float3 transmission=exp(-sigma*max(distance,0)*(below?1:opacity));
	if(hit&&!below&&controls.response.w>0){uint w,h;opticalReceiverNormals.GetDimensions(w,h);uint2 pixel=min(uint2(uv*float2(w,h)),uint2(w-1,h-1));float4 receiverNormal=opticalReceiverNormals.Load(int3(pixel,0));
		#if TERRAENGINE_WATER_OCEAN_SHAPES
		float receiverBottom=controls.edges.z==0u?controls.levelDepth.x-controls.levelDepth.y:controls.levelDepth.z;
		if(receiverNormal.w>.5&&OpticalWet(receiver.xz,controls)>.5&&receiver.y<controls.levelDepth.x&&receiver.y>=receiverBottom)
#else
		if(receiverNormal.w>.5&&OpticalWet(receiver.xz,controls)>.5&&receiver.y<controls.levelDepth.x&&receiver.y>=controls.levelDepth.x-controls.levelDepth.y)
#endif
			background*=OpticalCaustic(input.currentLocal,normal,receiver,receiverNormal.xyz,1/body.absorptionAndIor.w,controls.response.w);
	}
	float3 scatter=below?controls.underwaterVisibility.rgb:body.scatterAndOpacity.rgb;
	float3 refracted=background*transmission+scatter*(1-transmission);
	// Disabled reflections run no screen-space ray or environment lookup.
	// Total internal reflection still prevents transmitting through the top.
	if(controls.response.y<=0)return totalInternal?controls.underwaterVisibility.rgb:refracted;
	float3 reflectedDirection=reflect(incident,n);float2 reflectionUv;float3 reflectionPoint;
	bool reflected=OpticalTrace(view,input.currentLocal+n*.002,reflectedDirection,asfloat(opticalData.Load4(0)).w,min(options.x,64u),false,reflectionUv,reflectionPoint);
	float3 reflection=reflected?OpticalColor(reflectionUv,1-controls.response.x):(below?controls.underwaterVisibility.rgb:OpticalEnvironment(reflectedDirection,1-controls.response.x));
	if(below) {float path=length(input.currentLocal-camera)+(reflected?length(reflectionPoint-input.currentLocal):controls.underwaterVisibility.w*8);
		#if TERRAENGINE_WATER_OCEAN_SHAPES
		if(controls.edges.z!=0u)path=distance+OpticalOceanPathLength(input.currentLocal,reflectedDirection,reflected?length(reflectionPoint-input.currentLocal):controls.underwaterVisibility.w*8,controls);
#endif
		float3 attenuation=exp(-sigma*path);reflection=reflection*attenuation+controls.underwaterVisibility.rgb*(1-attenuation); }
	return lerp(refracted,reflection,saturate(fresnel));
}
#endif
