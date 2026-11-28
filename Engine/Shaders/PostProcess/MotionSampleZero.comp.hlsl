// A coverage sample is one physical surface, not an average of velocities.
[[vk::binding(0, 0)]] Texture2DMS<float4, 4> rasterMotion;
[[vk::binding(1, 0)]] [[vk::image_format("rgba32f")]] RWTexture2D<float4> selectedMotion;
[numthreads(8, 8, 1)]
void main(uint3 pixel : SV_DispatchThreadID)
{
	uint width, height;
	selectedMotion.GetDimensions(width, height);
	if(pixel.x >= width || pixel.y >= height) return;
	float4 motion = rasterMotion.Load(int2(pixel.xy), 0);
	// Invalid/ambiguous previous history remains explicitly invalid. Preserve
	// valid sample-zero bits without averaging, clamping or inventing motion.
	selectedMotion[pixel.xy] = all(isfinite(motion)) && motion.w == 1.0f
		? motion : float4(0, 0, 0, 0);
}
