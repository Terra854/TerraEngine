// Emit retained, boundary-conforming triangles. No screen grid or substitute mesh.
#include "WaterSurfaceCommon.hlsli"
struct WaterSurfaceDraw
{
	uint firstTriangle;
	uint triangleCount;
	uint bodyCount;
	uint reserved0;
};
[[vk::push_constant]] ConstantBuffer<WaterSurfaceDraw> waterDraw;

WaterSurfaceVertex WaterRejectVertex()
{
	WaterSurfaceVertex result=(WaterSurfaceVertex)0;
	result.position=float4(0,0,-1,1);
	result.previousRasterClip=result.cameraPreviousRasterClip=float4(0,0,0,1);
	result.invalidity=result.cameraInvalidity=1.0f;
	return result;
}
WaterSurfaceVertex WaterPullVertex(uint vertexRow,uint bodyRow,uint primitiveId)
{
	WaterSurfaceVertex result=WaterRejectVertex();
	uint count,stride;waterVertices.GetDimensions(count,stride);
	if(vertexRow>=count || stride!=48u) return result;
	WaterVertexGpu vertex=waterVertices[vertexRow];WaterBodyGpu body=waterBodies[bodyRow];
	WaterViewGpu view=waterViews[0];
	if(vertex.currentPosition.w!=1 || body.currentOriginLocal.w!=1
		|| vertex.currentSurface.w<1 || (vertex.currentSurface.w>2 && vertex.currentSurface.w!=3) || !all(isfinite(vertex.currentSurface))
		|| !all(isfinite(vertex.currentPosition)) || !all(isfinite(body.currentOriginLocal))) return result;
	float3 currentLocal=vertex.currentPosition.xyz+body.currentOriginLocal.xyz;
	float4 currentClip=mul(view.motion.currentRasterViewProjection,float4(currentLocal,1));
	if(!all(isfinite(currentClip))) return result;
	#if WATER_SPILL_NORMALS
	uint normalCount,normalStride;waterSpillNormals.GetDimensions(normalCount,normalStride);
	if(normalStride!=16u || normalCount!=count || vertexRow>=normalCount)return result;
	float4 fullNormal=waterSpillNormals[vertexRow];
	if(!all(isfinite(fullNormal)) || (fullNormal.w!=0 && fullNormal.w!=1))return result;
	if(fullNormal.w==1 && abs(dot(fullNormal.xyz,fullNormal.xyz)-1)>0.001)return result;
	result.fullNormal=fullNormal;
#endif
	result.position=currentClip;result.currentLocal=currentLocal;result.surfaceGradient=vertex.currentSurface.xy;
	result.diffuseFoam=vertex.currentSurface.w==3.0f ? -1.0f : vertex.currentSurface.w-1.0f;
	result.bodyRow=bodyRow;result.primitiveId=primitiveId;
	// Each origin was localized against its own retained canonical reference.
	// Never subtract large float-world coordinates to invent previous positions.
	if(MotionViewIsQualified(view.motion) && vertex.previousPosition.w==1 && body.previousOriginLocal.w==1
		&& all(isfinite(vertex.previousPosition)) && all(isfinite(body.previousOriginLocal)))
	{
		float3 previous=vertex.previousPosition.xyz+body.previousOriginLocal.xyz;
		float4 clip=mul(view.motion.previousRasterViewProjection,float4(previous,1));
		if(MotionFiniteClip(clip)) {result.previousRasterClip=clip;result.invalidity=0;}
	}
	if(MotionViewIsQualified(view.motion)
#if WATER_SPILL_NORMALS
		// Primary camera-only history is unchanged. New spill topology has no
		// predecessor, so it cannot borrow the original plane's camera motion.
		&& (fullNormal.w==0 || vertex.previousPosition.w==1)
#endif
		&& body.currentOriginInPreviousReference.w==1
		&& all(isfinite(body.currentOriginInPreviousReference)))
	{
		float3 previousCamera=vertex.currentPosition.xyz+body.currentOriginInPreviousReference.xyz;
		float4 clip=mul(view.motion.previousRasterViewProjection,float4(previousCamera,1));
		if(MotionFiniteClip(clip)) {result.cameraPreviousRasterClip=clip;result.cameraInvalidity=0;}
	}
	return result;
}
[outputtopology("triangle")]
[numthreads(16,1,1)]
void main(uint lane:SV_GroupIndex,uint3 group:SV_GroupID,
	out vertices WaterSurfaceVertex vertices[48],out indices uint3 triangles[16])
{
	uint viewCount,viewStride,triangleCount,triangleStride,bodyCount,bodyStride;
	waterViews.GetDimensions(viewCount,viewStride);waterTriangles.GetDimensions(triangleCount,triangleStride);
	waterBodies.GetDimensions(bodyCount,bodyStride);
	uint count=0,first=0;
	if(viewCount==1u && viewStride==256u && triangleStride==16u && bodyStride==96u
		&& bodyCount==waterDraw.bodyCount && waterDraw.reserved0==0u
		&& waterDraw.firstTriangle<=triangleCount && waterDraw.triangleCount<=triangleCount-waterDraw.firstTriangle
		&& group.x<=0xffffffffu/16u)
	{
		uint offset=group.x*16u;
		if(offset<waterDraw.triangleCount) {first=waterDraw.firstTriangle+offset;count=min(16u,waterDraw.triangleCount-offset);}
	}
	SetMeshOutputCounts(count*3u,count);
	if(lane>=count) return;
	uint4 triangleRow=waterTriangles[first+lane];uint base=lane*3u;
	[unroll] for(uint corner=0u;corner<3u;++corner)
	{
		if(triangleRow.w<bodyCount) vertices[base+corner]=WaterPullVertex(triangleRow[corner],triangleRow.w,first+lane);
		else vertices[base+corner]=WaterRejectVertex();
	}
	triangles[lane]=uint3(base,base+1u,base+2u);
}
