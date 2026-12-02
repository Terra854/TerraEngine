#include "WaterFineRateScope.h"
#include "WaterNativeTrace.h"
#include "Tests/Support/PostProcessing/GraphicsFixtureFileRead.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <set>
#include <stdexcept>
#ifdef _WIN32
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#endif

namespace TerraEngine::TestSupport::WaterFineRate
{
	namespace
	{
		using Json = nlohmann::json;
		void Need(bool condition) { if(!condition) throw std::runtime_error("Unqualified Water fine scope."); }
		std::uint64_t Wide(const Json& value)
		{
			Need(value.is_string()); const auto text = value.get<std::string>(); std::uint64_t result = 0;
			const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
			Need(!text.empty() && parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size()); return result;
		}
		bool Digest(std::string_view text)
		{
			return text.size() == 64 && std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
		}
		std::string Hash(std::string_view bytes)
		{
#ifdef _WIN32
			// Hash the same immutable read generation that is parsed below. The
			// environment digest cannot certify different bytes or just a filename.
			struct Algorithm { BCRYPT_ALG_HANDLE value = nullptr; ~Algorithm() { if(value) BCryptCloseAlgorithmProvider(value, 0); } } algorithm;
			Need(BCryptOpenAlgorithmProvider(&algorithm.value, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0);
			DWORD length = 0, returned = 0;
			Need(BCryptGetProperty(algorithm.value, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length), sizeof(length), &returned, 0) >= 0);
			std::vector<std::uint8_t> storage(length);
			struct HashOwner { BCRYPT_HASH_HANDLE value = nullptr; ~HashOwner() { if(value) BCryptDestroyHash(value); } } hash;
			Need(BCryptCreateHash(algorithm.value, &hash.value, storage.data(), length, nullptr, 0, 0) >= 0);
			Need(BCryptHashData(hash.value, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())), static_cast<ULONG>(bytes.size()), 0) >= 0);
			std::array<std::uint8_t, 32> result{}; Need(BCryptFinishHash(hash.value, result.data(), 32, 0) >= 0);
			constexpr char hex[] = "0123456789abcdef"; std::string encoded;
			for(const auto value : result) { encoded += hex[value >> 4]; encoded += hex[value & 15]; } return encoded;
#else
			(void)bytes; throw std::runtime_error("The installed native scope needs the Windows SHA-256 provider.");
#endif
		}
		bool SameTuple(const Json& row, const Json& requested)
		{
			for(const auto* key : {"aaMode", "upscalingMode", "vrsEnabled", "internalScale", "sharpness"})
				if(row.at(key) != requested.at(key)) return false;
			return true;
		}
	}

	std::uint64_t ReadManagedGraphicsRequest(const Renderer::GraphicsSettings::GraphicsSettingsSnapshot& selected) noexcept
	{
		using namespace Renderer::GraphicsSettings;
		const auto& intent = selected.acceptedIntent;
		return intent && intent->lifecycle == selected.lifecycle
			&& intent->provenance.origin == GraphicsRequestOrigin::ManagedGameplay
			? intent->requestId : 0u;
	}

	std::optional<OwnedScope> ReadCombinedScope(std::uint64_t frame,
		const Renderer::GraphicsSettings::GraphicsSettingsSnapshot& selected) noexcept
	{
		using namespace Renderer::GraphicsSettings;
		if(!WaterNativeTrace::Enabled() || frame % 30 != 0) return {};
		const auto* directory = std::getenv("TERRAENGINE_WATER_COMBINED_ROOT");
		const auto* nonce = std::getenv("TERRAENGINE_WATER_COMBINED_RUN_NONCE");
		const auto* host = std::getenv("TERRAENGINE_WATER_COMBINED_HOST_TYPE");
		const auto* digest = std::getenv("TERRAENGINE_WATER_FINE_SCOPE_SHA256");
		const auto* adapter = std::getenv("TERRAENGINE_WATER_VULKAN_UUID");
		if(!directory || !nonce || !host || !digest || !adapter || !Digest(digest)
			|| (std::string_view(host) != "EditorGameView" && std::string_view(host) != "ExportedRuntime")) return {};
		try
		{
			const std::filesystem::path root(directory); Need(root.is_absolute());
			const auto scopeBytes = ReadGraphicsFixtureFile(root / "water-fine-scope.json", 64u * 1024u);
			const auto observationBytes = ReadGraphicsFixtureFile(root / "water-combined-observation.json", 128u * 1024u);
			const auto tableBytes = ReadGraphicsFixtureFile(root / "water-fine-case-table.json", 64u * 1024u);
			Need(scopeBytes && observationBytes && tableBytes && Hash(*scopeBytes) == digest);
			const auto pin = Json::parse(*scopeBytes); const auto observed = Json::parse(*observationBytes); const auto table = Json::parse(*tableBytes);
			Need(pin.at("schemaVersion") == 2 && pin.at("runNonce") == nonce && pin.at("hostType") == host && pin.at("adapterUuid") == adapter);
			Need(observed.at("schemaVersion") == 1 && observed.at("runNonce") == nonce && observed.at("hostType") == host
				&& observed.at("fixtureId") == "water-combined-route-v1" && observed.at("phase") == "NativeEvidence" && observed.at("failure") == "");
			Need(table.at("schemaVersion") == 1 && table.at("runNonce") == nonce && table.at("hostType") == host
				&& table.at("fixtureId") == "water-fine-selected-cases-v1" && Hash(*tableBytes) == pin.at("caseTableSha256"));
			Need(Digest(pin.at("sceneSha256").get<std::string>()) && Digest(table.at("installedMatrixSha256").get<std::string>()));
			const auto manifestName = pin.at("hostManifestName").get<std::string>();
			Need(manifestName == "host-manifest.json" || manifestName == "water-fine-selected-manifest.json");
			const auto manifestBytes = ReadGraphicsFixtureFile(root / manifestName, 256u * 1024u);
			Need(manifestBytes && Hash(*manifestBytes) == pin.at("hostManifestSha256")); const auto manifest = Json::parse(*manifestBytes);
			Need(manifest.at("schemaVersion") == 1 && manifest.at("runNonce") == nonce && manifest.at("hostType") == host);
			const auto& cases = table.at("cases"); const auto& checkpointCases = observed.at("cases");
			Need(cases.is_array() && !cases.empty() && cases.size() <= 24 && checkpointCases.size() == cases.size() && manifest.at("cases").size() == cases.size());
			const Json* current = nullptr; std::set<std::string> ids;
			for(std::size_t index = 0; index < cases.size(); ++index)
			{
				const auto& row = cases[index]; const auto id = row.at("caseId").get<std::string>();
				Need(ids.insert(id).second && checkpointCases[index].at("caseId") == id && SameTuple(checkpointCases[index], row.at("requested")));
				Need(manifest.at("cases")[index].at("caseId") == id && manifest.at("cases")[index].at("requested") == row.at("requested"));
				if(observed.at("caseId") == id) current = &row;
			}
			Need(current); const auto& requested = current->at("requested");
			// An Off case is not a VRS observation request. A suffix or revision
			// alone never grants permission to instrument another selected mode.
			Need(requested.at("vrsEnabled") == true);
			const auto& receipt = observed.at("receipt"); const auto& effective = observed.at("effective");
			const auto managedRequest = ReadManagedGraphicsRequest(selected);
			Need(managedRequest && selected.acceptedIntent->sequence && receipt.at("state") == "Applied"
				&& Wide(receipt.at("requestId")) == managedRequest && observed.at("requestId") == receipt.at("requestId"));
			for(const auto id : {GraphicsSettingId::AntiAliasingMode, GraphicsSettingId::UpscalingMode, GraphicsSettingId::InternalResolutionScale,
				GraphicsSettingId::UpscalingSharpness, GraphicsSettingId::VariableRateShading})
				Need(std::find(selected.acceptedIntent->affectedSettings.begin(), selected.acceptedIntent->affectedSettings.end(), id) != selected.acceptedIntent->affectedSettings.end());
			const auto appliedFrame = Wide(receipt.at("appliedFrameId"));
			Need(appliedFrame && appliedFrame <= frame && Wide(receipt.at("effectiveRevision")) > 0
				&& effective.at("revision") == receipt.at("effectiveRevision") && Wide(effective.at("frameId")) >= appliedFrame && Wide(effective.at("frameId")) <= frame);
			const auto& lifecycle = selected.lifecycle;
			Need(lifecycle.projectGeneration && lifecycle.rendererSessionGeneration && lifecycle.backendResourceGeneration
				&& Wide(effective.at("project")) == lifecycle.projectGeneration && Wide(effective.at("play")) == lifecycle.playSessionGeneration
				&& Wide(effective.at("renderer")) == lifecycle.rendererSessionGeneration && Wide(effective.at("backend")) == lifecycle.backendResourceGeneration);
			GraphicsAAConfiguration actual; Need(ResolveGraphicsAAConfiguration(selected.values, actual) == GraphicsRequestReason::None);
			Need(static_cast<std::uint32_t>(actual.antiAliasing) == requested.at("aaMode") && static_cast<std::uint32_t>(actual.upscaling) == requested.at("upscalingMode")
				&& actual.variableRateShading && actual.internalScale == requested.at("internalScale").get<float>() && actual.sharpening == requested.at("sharpness").get<float>()
				&& SameTuple(effective, requested) && selected.sampleCount == current->at("sampleCount") && effective.at("sampleCount") == selected.sampleCount);
			Need(selected.outputWidth == current->at("outputExtent")[0] && selected.outputHeight == current->at("outputExtent")[1]
				&& selected.internalWidth == current->at("internalExtent")[0] && selected.internalHeight == current->at("internalExtent")[1]
				&& effective.at("outputExtent") == current->at("outputExtent") && effective.at("internalExtent") == current->at("internalExtent"));
			OwnedScope scope; const auto water = ParseUUID(pin.at("waterObjectId").get<std::string>()); const auto& opaque = pin.at("opaqueObjects");
			Need(water && *water != EMPTY_UUID && opaque.is_array() && opaque.size() == 4);
			for(const auto& item : opaque) { const auto id = ParseUUID(item.get<std::string>()); Need(id && *id != EMPTY_UUID
				&& std::find(scope.opaqueObjects.begin(), scope.opaqueObjects.end(), *id) == scope.opaqueObjects.end()); scope.opaqueObjects.push_back(*id); }
			scope.waterObjectId = *water; scope.fixtureId = observed.at("fixtureId"); scope.runNonce = nonce; scope.bootId = observed.at("bootId");
			Need(!scope.bootId.empty() && scope.bootId.size() <= 64); scope.hostType = host; scope.caseId = observed.at("caseId"); scope.manifestSha256 = digest;
			scope.caseTableSha256 = pin.at("caseTableSha256"); scope.actualHostManifestSha256 = pin.at("hostManifestSha256");
			scope.managedRequestId = managedRequest; scope.appliedFrameId = appliedFrame;
			scope.aaMode = static_cast<std::uint32_t>(actual.antiAliasing); scope.upscalingMode = static_cast<std::uint32_t>(actual.upscaling);
			scope.sampleCount = actual.sampleCount; scope.internalScale = actual.internalScale; scope.sharpness = actual.sharpening; scope.vrsEnabled = actual.variableRateShading;
			scope.internalWidth = selected.internalWidth; scope.internalHeight = selected.internalHeight; scope.outputWidth = selected.outputWidth; scope.outputHeight = selected.outputHeight;
			return scope;
		}
		catch(...) { return {}; }
	}
}
