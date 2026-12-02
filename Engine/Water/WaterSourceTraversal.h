// T059 proposal: deterministic ordering of supplied wet/solid receipts only.
// Traversal, provider query execution and disturbance deposition belong to T062.
#pragma once
#include "Water/WaterTypes.h"
#include "Physics/PhysicsTypes.h"
#include <cmath>
#include <optional>
#include <span>
namespace TerraEngine::Water::SourceTraversal
{
	struct SourceKey
	{
		UUID objectId{};
		std::uint64_t scene=0,objectGeneration=0,componentGeneration=0;
		bool operator==(const SourceKey&) const = default;
	};
	struct SegmentKey
	{
		SourceKey source;
		Physics::PhysicsWorldHandle world;
		Physics::PhysicsFrameHandle frame;
		std::uint64_t providerTick=0,waterEpoch=0,waterTick=0,segmentSequence=0;
		bool operator==(const SegmentKey&) const = default;
	};
	struct WetCandidate
	{
		WaterBodyIdentity body;
		std::uint64_t componentGeneration=0;
		double fraction=0;
		Scene::WorldPosition hitPosition;
	};
	enum class SolidStatus { ResolvedNoHit,ResolvedHit,Unavailable,Truncated };
	struct SolidReceipt
	{
		SegmentKey segment;
		SolidStatus status=SolidStatus::Unavailable;
		double fraction=0;
		std::optional<Physics::PhysicsBodyHandle> excludedSourceBody;
	};
	enum class Decision { WetHit,Miss,Blocked,Stopped,Stale,Incomplete,Invalid,Capacity };
	struct Result
	{
		Decision decision=Decision::Invalid;
		std::optional<WetCandidate> selected;
		std::uint64_t publicationRevision=0;
		WaterTime time;
	};
	inline bool Canonical(const Scene::WorldPosition& point) noexcept
	{
		for(int i=0;i<3;++i) if(!std::isfinite(point.offsetMetres[i])
			||point.offsetMetres[i]<-Scene::kWorldCellHalfEdgeMetres||point.offsetMetres[i]>=Scene::kWorldCellHalfEdgeMetres) return false;
		return true;
	}
	// Inputs are already classified exact-tick wet candidates and a copied
	// exact-step solid receipt. No boolean here is proof of live Jolt acceptance.
	inline Result Decide(const WaterSurfaceState& retained,const SegmentKey& segment,const SourceKey& protectedCurrent,
		std::span<const WetCandidate> candidates,bool wetTraversalComplete,std::size_t candidateBudget,
		const SolidReceipt& solid,std::optional<Physics::PhysicsBodyHandle> expectedSourceExclusion,
		bool emissionEnabled,bool alreadyEmittedEligibleSegment) noexcept
	{
		Result result;result.publicationRevision=retained.publicationRevision;result.time=retained.time;
		const auto fail=[&](Decision d){result.decision=d;return result;};
		if(segment.source.objectId==EMPTY_UUID||!segment.source.scene||!segment.source.objectGeneration||!segment.source.componentGeneration
			||!segment.world.IsValid()||!segment.frame.IsValid()||!segment.providerTick||!segment.segmentSequence
			||!retained.publicationRevision||!retained.time.epoch||!std::isfinite(retained.time.seconds)||retained.time.seconds<0||!candidateBudget)
			return fail(Decision::Invalid);
		if(segment.source!=protectedCurrent||retained.sceneGeneration!=segment.source.scene||retained.time.epoch!=segment.waterEpoch
			||retained.time.tick!=segment.waterTick||solid.segment!=segment||solid.excludedSourceBody!=expectedSourceExclusion)
			return fail(Decision::Stale);
		if(expectedSourceExclusion && (!expectedSourceExclusion->IsValid()
			||expectedSourceExclusion->worldId!=segment.world.worldId||expectedSourceExclusion->worldGeneration!=segment.world.worldGeneration))
			return fail(Decision::Invalid);
		if(!emissionEnabled&&!alreadyEmittedEligibleSegment) return fail(Decision::Stopped);
		if(candidates.size()>candidateBudget) return fail(Decision::Capacity);
		if(!wetTraversalComplete||solid.status==SolidStatus::Unavailable||solid.status==SolidStatus::Truncated) return fail(Decision::Incomplete);
		if(solid.status!=SolidStatus::ResolvedHit&&solid.status!=SolidStatus::ResolvedNoHit) return fail(Decision::Invalid);
		if(solid.status==SolidStatus::ResolvedHit&&(!std::isfinite(solid.fraction)||solid.fraction<0||solid.fraction>1)) return fail(Decision::Invalid);
		const WetCandidate* best=nullptr;std::int32_t bestPriority=0;
		for(const auto& candidate:candidates)
		{
			if(!std::isfinite(candidate.fraction)||candidate.fraction<0||candidate.fraction>1||!Canonical(candidate.hitPosition)
				||candidate.body.objectId==EMPTY_UUID||!candidate.body.objectGeneration||!candidate.body.authoredRevision||!candidate.componentGeneration)
				return fail(Decision::Invalid);
			for(const auto& other:candidates)
				if(&other!=&candidate&&other.body==candidate.body&&other.fraction==candidate.fraction
					&&other.hitPosition!=candidate.hitPosition) return fail(Decision::Invalid);
			const WaterPreparedBody* body=nullptr;
			for(const auto& b:retained.bodies)
				if(b&&b->identity.objectId==candidate.body.objectId)
				{
					if(body) return fail(Decision::Invalid); // ambiguous immutable owner list
					body=b.get();
				}
			if(!body||!body->enabled||(!body->boundary&&!body->outdoor)||body->identity!=candidate.body
				||body->componentGeneration!=candidate.componentGeneration||body->identity.sceneGeneration!=retained.sceneGeneration)
				return fail(Decision::Stale);
			// Same priority/UUID order as production SampleWaterSurface. Exact
			// fractions only: an epsilon could select a physically later body.
			if(!best||candidate.fraction<best->fraction||(candidate.fraction==best->fraction
				&&(body->priority>bestPriority||(body->priority==bestPriority&&candidate.body.objectId<best->body.objectId))))
			{best=&candidate;bestPriority=body->priority;}
		}
		// A blocker consumes an emitted parcel even when the receiving water
		// lies beyond this step. Keeping it alive would let a later arc leak
		// through the obstruction and create a false ripple.
		if (!best)
			return fail(solid.status == SolidStatus::ResolvedHit ? Decision::Blocked : Decision::Miss);
		// A coincident solid blocks conservatively; it cannot deposit behind it.
		if(solid.status==SolidStatus::ResolvedHit&&solid.fraction<=best->fraction) return fail(Decision::Blocked);
		result.decision=Decision::WetHit;result.selected=*best;return result;
	}
}
