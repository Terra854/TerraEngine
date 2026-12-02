// Scratch native mirror of the actual compiled SPIR-V layout, not authored data.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
namespace TerraEngine::Renderer::Vulkan::WaterDraft
{
	using Float4=std::array<float,4>;
	using UInt4=std::array<std::uint32_t,4>;
	using Matrix4=std::array<float,16>; // Column-major, already Vulkan/jittered.
	struct alignas(16) WaterViewGpu
	{
		Matrix4 currentRasterViewProjection,previousRasterViewProjection;
		Float4 jitterUV;
		UInt4 extents,recordingTokens,state;
		Matrix4 inverseCurrentRasterViewProjection;
	};
	struct alignas(16) WaterVertexGpu {Float4 currentPosition,previousPosition,currentSurface;}; // GradientXZ, vertical velocity, 1 + foam when valid.
	struct alignas(16) WaterTriangleGpu {UInt4 indicesAndBody;};
	struct alignas(16) WaterBodyGpu
	{
		Float4 currentOriginLocal,previousOriginLocal,currentOriginInPreviousReference;
		Float4 scatterAndOpacity,absorptionAndIor;
		UInt4 nativeIdentity;
	};
	struct alignas(16) WaterSurfaceDraw
	{
		std::uint32_t firstTriangle,triangleCount,bodyCount,reserved0;
	};
	static_assert(std::is_standard_layout_v<WaterViewGpu> && sizeof(WaterViewGpu)==256);
	static_assert(offsetof(WaterViewGpu,jitterUV)==128 && offsetof(WaterViewGpu,extents)==144);
	static_assert(offsetof(WaterViewGpu,recordingTokens)==160 && offsetof(WaterViewGpu,state)==176);
	static_assert(offsetof(WaterViewGpu,inverseCurrentRasterViewProjection)==192);
	static_assert(sizeof(WaterVertexGpu)==48 && offsetof(WaterVertexGpu,previousPosition)==16 && offsetof(WaterVertexGpu,currentSurface)==32);
	static_assert(sizeof(WaterTriangleGpu)==16 && sizeof(WaterSurfaceDraw)==16);
	static_assert(sizeof(WaterBodyGpu)==96 && offsetof(WaterBodyGpu,nativeIdentity)==80);
	static_assert(offsetof(WaterBodyGpu,scatterAndOpacity)==48 && offsetof(WaterBodyGpu,absorptionAndIor)==64);
}
