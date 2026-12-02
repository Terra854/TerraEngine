// Protected lifecycle for copied C# WaterSource authoring.
#pragma once
#include <cstdint>

namespace TerraEngine::Water::ManagedSource
{
	void BeginRuntimeAuthorityProtected() noexcept;
	void EndRuntimeAuthorityProtected() noexcept;
	void CaptureRuntimeSourcesProtected(std::uint64_t schedulerFrame) noexcept;
	void DispatchRuntimeSourceRequestsProtected();
}
