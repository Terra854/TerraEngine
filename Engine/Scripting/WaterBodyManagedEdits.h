// Detached body edits. Read snapshots need the same bounded protected-published
// lease owner as Source, but this module never edits its store or queue code.
#pragma once
#include "Components/WaterBodyComponent.h"
#include "Scene/TransactionalMutation.h"
#include <optional>
namespace TerraEngine::Water::ManagedBody
{
	inline constexpr std::size_t kBodyEditMaximumBytes=1048576;
	struct AuthoringSnapshot {
		bool activeInHierarchy=false;
		std::uint32_t entity=0;UUID objectId=EMPTY_UUID;
		std::uint64_t sceneGeneration=0,objectGeneration=0,componentGeneration=0,transformRevision=0,playSessionGeneration=0,authoringLease=0,snapshotFrameId=0;
		WaterBodyComponent authored;Scene::TransactionReadSet observations;
	};
	struct WaveAmplitudePatch {WaveBand band=WaveBand::Swell;std::uint32_t sourceIndex=0;double amplitudeMetres=0;};
	struct BodyPatch {
		std::optional<bool> active,localDisturbancesEnabled,localDisplacementEnabled,ambientStill,meanCurrentEnabled;
		std::optional<std::uint32_t> preset;
		std::optional<WaveAmplitudePatch> waveAmplitude;
		std::optional<double> riverCurrentSpeedMetresPerSecond;
		std::optional<double> widthMetres,lengthMetres,yawRadians,waterlineMetres,bottomDepthMetres;
	};
	struct EditRequest {AuthoringSnapshot expected;BodyPatch patch;};
	nlohmann::json EncodeAuthoringSnapshot(const AuthoringSnapshot&);
	TERRAENGINE_API bool DecodeEdit(std::string_view,EditRequest&,std::string& reason);
	TERRAENGINE_API std::optional<Scene::Transaction> PrepareEdit(const EditRequest&,const AuthoringSnapshot& protectedCurrent,std::uint64_t requestId,std::string& reason);
}
