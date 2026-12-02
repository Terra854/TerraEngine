// Durable source emission authoring only. Stream segments, query handles,
// revisions and provider owners are transient and never serialized here.
#pragma once
#include "Core/Object/Component.h"
#include "Scene/WorldCoordinate.h"
struct WaterSourceComponent final : Component<WaterSourceComponent>
{
	static constexpr std::string_view kComponentName="WaterSourceComponent";
	static constexpr bool kTransactionalAuthoringSafe=true;
	// Provisional bounded commissioning policy; parent approves before promotion.
	static constexpr double kMaximumFlowCubicMetresPerSecond=1.0;
	static constexpr double kMaximumSpeedMetresPerSecond=100.0;
	static constexpr double kMaximumLocalOutletMetres=8192.0;
	bool enabled=false;
	glm::dvec3 localOutletMetres{0,-0.6,0};
	glm::dvec3 localDirection{0,-1,0};
	double volumeFlowCubicMetresPerSecond=0.0005;
	double speedMetresPerSecond=1.0;
	TERRAENGINE_API static bool ValidateCompleteAuthored(const WaterSourceComponent&,std::string& reason);
	TERRAENGINE_API bool ValidateAuthoredValues() const;
	TERRAENGINE_API static bool MatchesAuthoredValues(const WaterSourceComponent&,const WaterSourceComponent&) noexcept;
	TERRAENGINE_API static nlohmann::json SerializeAuthored(const WaterSourceComponent&);
	TERRAENGINE_API static bool DeserializeAuthored(WaterSourceComponent&,const nlohmann::json&);
	TERRAENGINE_API static void reflect(entt::meta_factory<WaterSourceComponent>&);
	// Scalar aliases let typed transactions edit double positions without a new
	// JSON wire variant; the final whole batch must still pass validation.
	void SetOutletX(double x){localOutletMetres.x=x;} double GetOutletX()const{return localOutletMetres.x;}
	void SetOutletY(double y){localOutletMetres.y=y;} double GetOutletY()const{return localOutletMetres.y;}
	void SetOutletZ(double z){localOutletMetres.z=z;} double GetOutletZ()const{return localOutletMetres.z;}
};
static_assert(std::is_copy_constructible_v<WaterSourceComponent>);
static_assert(std::is_nothrow_move_constructible_v<WaterSourceComponent>);
static_assert(std::is_nothrow_move_assignable_v<WaterSourceComponent>);
static_assert(std::is_nothrow_destructible_v<WaterSourceComponent>);

namespace TerraEngine::Water
{
	enum class WaterSourceOutletReason { Ready,InvalidAuthoring,UnsupportedTransform,CoordinateFailure };
	struct WaterSourceWorldOutlet
	{
		WaterSourceOutletReason reason=WaterSourceOutletReason::InvalidAuthoring;
		Scene::WorldCoordinateError worldError=Scene::WorldCoordinateError::None;
		Scene::WorldPosition position;
		glm::dvec3 direction{0.0};
		std::uint64_t transformRevision=0;
	};
	// Copied math only. Caller supplies the exact protected or provider-owned
	// pose and later checks source lifetime; no live Transform lookup occurs.
	TERRAENGINE_API WaterSourceWorldOutlet ResolveWaterSourceOutlet(const WaterSourceComponent&,const Scene::WorldPose&);
}
