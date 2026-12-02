// Soft transparent contact shell. Actual pipeline depth-tests, never writes
// depth, and masks integer picking. This fragment emits only HDR color0.
#include "WaterStreamCommon.hlsli"
// Kept as a specialization constant so the native factory can qualify the
// actual contact fragment family rather than trusting a caller boolean.
[[vk::constant_id(701)]] const uint waterContactAbi=0x434f4e54u;
float4 main(WaterStreamVertex input):SV_Target0
{
	if(waterContactAbi!=0x434f4e54u)discard;
	uint count,stride;effectSegments.GetDimensions(count,stride);
	if(input.row>=count||stride!=96u)discard;
	WaterEffectSegmentGpu p=effectSegments[input.row];WaterEffectViewGpu view=effectViews[0];
	float normalLength=dot(input.normal,input.normal);
	float3 toCamera=view.cameraLocal.xyz-input.localPosition;float distanceSquared=dot(toCamera,toCamera);
	if(!all(isfinite(input.normal))||!isfinite(normalLength)||normalLength<1e-12||!isfinite(distanceSquared)||distanceSquared<1e-12)discard;
	float3 normal=input.normal*rsqrt(normalLength);float facing=dot(normal,toCamera*rsqrt(distanceSquared));
	if(facing<=0)discard; // Far shell does not accumulate a second layer.
	float3 direction=view.directionToLightIntensity.xyz;float lightLength=length(direction);
	float diffuse=lightLength>1e-6?max(0,dot(normal,direction/lightLength)):0;
	float3 radiance=max(0,view.ambientRadiance.xyz)+max(0,view.lightRadiance.xyz)*max(0,view.directionToLightIntensity.w)*diffuse;
	float alpha=p.colorOpacity.w*smoothstep(0.0f,0.35f,facing);
	float3 color=max(0,p.colorOpacity.xyz)*radiance;
	if(!all(isfinite(color))||!isfinite(alpha)||alpha<0||alpha>1)discard;
	return float4(color*alpha,alpha); // Exactly the existing premultiplied blend convention.
}
