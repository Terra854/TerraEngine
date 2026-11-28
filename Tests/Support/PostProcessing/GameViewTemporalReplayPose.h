// Validation-only protected pose producer. No JSON parsing, GPU work or render
// eligibility is inferred here; callers arm only after Observe proves readiness.
#pragma once
#include "GameViewGraphicsReplayAdmission.h"
#include "Animation/Runtime/AnimationCommandQueue.h"
#include "Scene/TransactionalMutation.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>
namespace TerraEngine::TestSupport {
	struct GameViewReplayGeometry {
		std::string name;
		std::int32_t depth=0;
		std::array<std::array<std::int64_t,2>,4> verticesTicks{};
	};
	struct GameViewTemporalReplayPoseRequest {
		GameViewGraphicsReplayPermit permit;
		std::string poseSha256,transactionId;
		std::int64_t simulationTick=0;
		std::uint64_t producerSequence=0;
		std::vector<GameViewReplayGeometry> geometry,referenceGeometry;
		bool replaceRibbon=false;
	};
	struct GameViewReplayObjectProof {
		std::string name;
		UUID objectId=EMPTY_UUID;
		std::uint64_t lifetimeGeneration=0;
		Scene::WorldPose expectedPose;
	};
	struct GameViewTemporalReplayPoseReceipt {
		std::uint64_t permitId=0;
		Scene::TransactionResult scene;
		Animation::AnimationCommandBatchReceipt animation;
		UUID animatorObjectId=EMPTY_UUID,retiredObjectId=EMPTY_UUID,replacementObjectId=EMPTY_UUID;
		std::vector<GameViewReplayObjectProof> objects;
	};
	struct GameViewTemporalReplayPoseObservation {
		bool ready=false;
		std::uint64_t permitId=0,poseGeneration=0;
		std::int64_t resolvedTick=0;
		UUID animatorObjectId=EMPTY_UUID,replacementObjectId=EMPTY_UUID;
		std::string detail;
	};
	// Protected pre-Animation boundary: commit one typed scene transaction, then
	// queue real Pause/Seek commands. The caller owns raster closure throughout.
	bool BeginGameViewTemporalReplayPose(const GameViewTemporalReplayPoseRequest&,
		GameViewTemporalReplayPoseReceipt&,std::string& reason) noexcept;
	// Protected after scene flush and Animation completion. true+!ready means
	// pending; false is rejection. Only true+ready may arm a render permit.
	bool ObserveGameViewTemporalReplayPose(const GameViewTemporalReplayPoseRequest&,
		const GameViewTemporalReplayPoseReceipt&,GameViewTemporalReplayPoseObservation&,std::string& reason) noexcept;
}
