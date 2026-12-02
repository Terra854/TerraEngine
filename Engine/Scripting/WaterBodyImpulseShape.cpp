#include "WaterBodyImpulseShape.h"
#include "Scene/WorldCoordinate.h"
#include "Water/WaterBoundary.h"
#include <cmath>
namespace TerraEngine::Water::ManagedBody
{
	ImpulseReason ValidateImpulseShape(const NativeWaterImpulseRequest& v) noexcept
	{
		if(v.header.version!=1||v.header.size!=sizeof(v))return ImpulseReason::Header;
		if(!(v.body.objectIdFirst||v.body.objectIdSecond)||!v.body.sceneGeneration||!v.body.objectGeneration||!v.body.componentGeneration||!v.body.authoredRevision||!v.body.transformRevision||!v.authoringLease)return ImpulseReason::Identity;
		if(!v.expected.sceneGeneration||!v.expected.publicationRevision||!v.expected.epoch||!std::isfinite(v.expected.seconds)||v.expected.seconds<0||v.expected.tick==UINT64_MAX||v.targetTick!=v.expected.tick+1||v.body.sceneGeneration!=v.expected.sceneGeneration)return ImpulseReason::Expected;
		const auto offset=[](double x){return std::isfinite(x)&&x>=-Scene::kWorldCellHalfEdgeMetres&&x<Scene::kWorldCellHalfEdgeMetres;};
		if(!offset(v.position.offsetX)||!offset(v.position.offsetY)||!offset(v.position.offsetZ))return ImpulseReason::Position;
		// Match the existing native radius cap, with a conservative v1 velocity
		// cap additionally checked against actual prepared solver controls later.
		if(!std::isfinite(v.radiusMetres)||v.radiusMetres<=0||v.radiusMetres>kMaximumWaterBoundaryCoordinateMetres||!std::isfinite(v.velocityMetresPerSecond)||v.velocityMetresPerSecond==0||std::abs(v.velocityMetresPerSecond)>kManagedMaximumImpulseVelocity)return ImpulseReason::Excitation;
		return ImpulseReason::None;
	}
}
