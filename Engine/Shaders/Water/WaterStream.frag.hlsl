// Premultiplied linear lighting from actual copied scene light/ambient inputs.
// Depth is tested by the native pass; this shader writes neither depth nor picking.
#include "WaterStreamCommon.hlsli"
float4 main(WaterStreamVertex input):SV_Target0
{
	uint count,stride;effectSegments.GetDimensions(count,stride);
	if(input.row>=count||stride!=96u)discard;
	WaterEffectSegmentGpu p=effectSegments[input.row];WaterEffectViewGpu v=effectViews[0];
	float3 normal=normalize(input.normal);
	// Analytic outward normal rejects the far shell without relying on projection winding.
	if(dot(normal,v.cameraLocal.xyz-input.localPosition)<=0)discard;float3 direction=v.directionToLightIntensity.xyz;
	float lightLength=length(direction);float diffuse=lightLength>1e-6?max(0,dot(normal,direction/lightLength)):0;
	float3 radiance=max(0,v.ambientRadiance.xyz)+max(0,v.lightRadiance.xyz)*max(0,v.directionToLightIntensity.w)*diffuse;
	float3 color=p.colorOpacity.xyz*radiance;float alpha=p.colorOpacity.w;
	if(!all(isfinite(color))||!isfinite(alpha)||alpha<0||alpha>1)discard;
	return float4(color*alpha,alpha);
}
