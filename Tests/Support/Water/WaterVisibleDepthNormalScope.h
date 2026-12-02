// Testing-only frozen scope. All view facts originate at the protected native
// caller.
#pragma once
#include "WaterVisibleDepthNormalNativeStage.h"
#include <filesystem>
#include <nlohmann/json.hpp>
namespace TerraEngine::TestSupport::WaterVisible
{
struct ScopeContext
{
	NativeRequest native;
	// These are copied actual active route controls, never client requests.
	std::uint32_t aaMode = 0, upscalingMode = 0;
	bool rateAttachment = false, underwaterVolume = false;
	std::string runNonce, bootId, hostType, levelSha256;
		std::shared_ptr<const Water::WaterSurfaceState> runtimePublication;
};
struct FrozenScope
{
	std::filesystem::path root;
	std::string sha256, bytes, cohortId;
	nlohmann::json document;
	std::vector<Pixel> pixels;
	// Exact source pointer survives worker/file IO. It is not completion proof.
	std::shared_ptr<const Renderer::Vulkan::WaterSurfaceUpload> upload;
};
// Parses bounded already-pinned bytes and checks exact native owner/view/stamp.
// Failure leaves the normal surface draw untouched; caller archives Unverified.
std::optional<FrozenScope> AdmitFrozenScope(std::string bytes, std::string expectedSha256, const ScopeContext &,
											std::string &reason);
// Uses the existing shared-reader helper so a writer's atomic rename is safe.
std::optional<FrozenScope> ReadFrozenScope(const std::filesystem::path &existingRoot, std::string expectedSha256,
										   const ScopeContext &, std::string &reason);
// This entry point itself invokes the real observer fence check. No overload
// can promote a client-supplied Observation to completed evidence.
bool WriteCompletedFrozenScope(const FrozenScope &, const std::shared_ptr<NativeStage> &, VkFence,
							   std::uint64_t completionSerial, std::string &reason);
// Pure serialization supports CPU tests only; this never writes a completion
// file.
nlohmann::json DescribeFrozenObservation(const FrozenScope &, const Observation &);
std::string VisibleSha256(std::string_view);
	std::optional<nlohmann::json> DescribeFrozenScopeOffer(const ScopeContext&,std::string&);
} // namespace TerraEngine::TestSupport::WaterVisible
