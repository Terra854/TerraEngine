// JoltPhysicsBackend.cpp - contained Jolt Physics 5.6 implementation.

#include "JoltPhysicsBackend.h"

#include "PhysicsJobAdapter.h"
#include "Physics/PhysicsCommands.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Collision/Shape/DecoratedShape.h>
#include <Jolt/Core/UnorderedSet.h>
#include <Jolt/Physics/Collision/Shape/EmptyShape.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/StreamWrapper.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Body/BodyAccess.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Body/BodyFilter.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/CollidePointResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/NarrowPhaseQuery.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/PhysicsMaterialSimple.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/TaperedCapsuleShape.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Geometry/RayAABox.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/ConeConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/Constraints/SixDOFConstraint.h>
#include <Jolt/Physics/Constraints/GearConstraint.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cfloat>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <numbers>
#include <numeric>
#include <optional>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace TerraEngine::Physics::Backend {
	namespace {
		constexpr std::uint32_t kJoltObjectLayerCount = 32U;
		constexpr std::size_t kMaximumCookedPayloadBytes = 64U * 1024U * 1024U;
		constexpr std::size_t kMaximumCookVertices = 4U * 1024U * 1024U;
		constexpr std::size_t kMaximumCookTriangles = 4U * 1024U * 1024U;
		constexpr std::string_view kJoltCookFormatFamily = "TerraEngine.Jolt.ShapeWithChildren";
		constexpr std::string_view kJoltProviderName = "Jolt";
		constexpr std::string_view kJoltProviderVersion = "5.7.0";
		constexpr std::string_view kJoltProviderRevision = "cb1a6244912555d12b580265ce7540de262eab44";
		constexpr std::uint32_t kJoltCookFormatVersion = 1U;

		PhysicsBackendResult Success(std::string message = {}) {
			return {PhysicsResultStatus::Success, PhysicsBackendErrorCode::None, std::move(message)};
		}

		PhysicsBackendResult Rejected(PhysicsBackendErrorCode error, std::string message) {
			return {PhysicsResultStatus::Rejected, error, std::move(message)};
		}

		PhysicsBackendResult ProviderFailure(std::string message, bool fatal = false) {
			return {
				fatal ? PhysicsResultStatus::InternalFailure : PhysicsResultStatus::ProviderFailure,
				fatal ? PhysicsBackendErrorCode::FatalProviderFailure : PhysicsBackendErrorCode::ProviderFailure,
				std::move(message)};
		}

		JPH::Vec3 ToJoltVector(const PhysicsVector3& value) {
			return JPH::Vec3(value.x, value.y, value.z);
		}

		JPH::RVec3 ToJoltPosition(const PhysicsVector3& value) {
			return JPH::RVec3(value.x, value.y, value.z);
		}

		JPH::Quat ToJoltRotation(const PhysicsQuaternion& value) {
			return JPH::Quat(value.x, value.y, value.z, value.w).Normalized();
		}

		PhysicsVector3 FromJoltVector(JPH::Vec3Arg value) {
			return {value.GetX(), value.GetY(), value.GetZ()};
		}

		JPH::Vec3 MovePlanarTowards(JPH::Vec3Arg current, JPH::Vec3Arg target, float maximumDelta) {
			const JPH::Vec3 difference = target - current;
			const float distance = difference.Length();
			if(distance <= maximumDelta || distance <= 1.0e-6F) return target;
			return current + difference * (maximumDelta / distance);
		}

		JPH::Vec3 ShapeLocomotionVelocity(JPH::Vec3Arg current, JPH::Vec3Arg target,
			float acceleration, float braking, float duration) {
			// Opposite intent first spends its braking budget getting to zero. Only
			// unused physical time may accelerate in the new direction.
			if(current.Dot(target) < 0.0F && current.LengthSq() > 1.0e-8F) {
				const float speed = current.Length();
				const float brakeDelta = braking * duration;
				if(brakeDelta < speed) return current * (1.0F - brakeDelta / speed);
				const float remaining = braking > 0.0F ? duration - speed / braking : 0.0F;
				return MovePlanarTowards(JPH::Vec3::sZero(), target,
					acceleration * std::max(0.0F, remaining));
			}
			const bool slowing = target.LengthSq() < current.LengthSq()
				&& current.Dot(target) >= 0.0F;
			return MovePlanarTowards(current, target,
				(slowing ? braking : acceleration) * duration);
		}

		PhysicsVector3 FromJoltPosition(JPH::RVec3Arg value) {
			return {
				static_cast<float>(value.GetX()),
				static_cast<float>(value.GetY()),
				static_cast<float>(value.GetZ())};
		}

		PhysicsQuaternion FromJoltRotation(JPH::QuatArg value) {
			return {value.GetX(), value.GetY(), value.GetZ(), value.GetW()};
		}

		// Jolt 5.7 first updates rotation, then translates (or resolves a linear
		// cast), then applies position constraints. Copy from those stable job
		// entries. The enclosing Update already owns the body locks and no ECS
		// access is involved. Nothing reads asynchronously after job settlement.
		class JoltDynamicSweepObserver final : public PhysicsJobStepObserver {
			struct BodySample {
				JPH::RVec3 center = JPH::RVec3::sZero();
				JPH::Quat rotation = JPH::Quat::sIdentity();
				JPH::Vec3 velocity = JPH::Vec3::sZero();
				bool active=false,linearCast=false;
			};
			struct Actor {
				JPH::BodyID id;
				std::array<BodySample,3> boundaries;
				JPH::Vec3 centerOffset = JPH::Vec3::sZero();
				PhysicsVector3 halfExtents;
				bool valid=true;
			};
		public:
			JoltDynamicSweepObserver(const JPH::PhysicsSystem& system,std::size_t count)
				: system(system),actors(count) {}

			void Bind(std::size_t row,JPH::BodyID id) noexcept {actors[row].id=id;}

			void Observe(PhysicsJobStepBoundary boundary) noexcept override {
				// Every position-constraint job passes here before it may write.
				// The first one copies the read set, and later jobs immediately
				// return. Without this gate an early solver could race the copy.
				std::lock_guard lock(boundaryMutex);
				const auto index=static_cast<std::size_t>(boundary);
				if(index==2&&observed==3)return;
				if(index!=observed){ordered=false;return;}
#ifdef JPH_ENABLE_ASSERTS
				JPH::BodyAccess::Grant access(JPH::BodyAccess::EAccess::Read,JPH::BodyAccess::EAccess::Read);
#endif
				for(auto& actor:actors) {
					if(actor.id.IsInvalid()||!actor.valid)continue;
					const auto* body=system.GetBodyLockInterfaceNoLock().TryGetBody(actor.id);
					if(!body||!body->IsDynamic()||!body->IsRigidBody()){actor.valid=false;continue;}
					auto& sample=actor.boundaries[index];
					sample.center=body->GetCenterOfMassPosition();
					sample.rotation=body->GetRotation();
					sample.active=body->IsActive();
					if(index==1) {
						sample.velocity=body->GetLinearVelocity();
						sample.linearCast=!body->IsSensor()&&body->GetMotionProperties()->GetMotionQuality()==JPH::EMotionQuality::LinearCast;
						actor.centerOffset=body->GetShape()->GetCenterOfMass();
						actor.halfExtents=FromJoltVector(body->GetShape()->GetWorldSpaceBounds(body->GetCenterOfMassTransform(),JPH::Vec3::sOne()).GetExtent());
					}
				}
				++observed;
			}

			bool Read(std::size_t row,float dt,PhysicsDynamicTranslation& output) const noexcept {
				const auto& actor=actors[row];
				if(!ordered||observed!=3||actor.id.IsInvalid()||!actor.valid)return false;
				const auto& initial=actor.boundaries[0];
				const auto& integrated=actor.boundaries[1];
				const auto& resolved=actor.boundaries[2];
				if(integrated.rotation!=resolved.rotation||!actor.halfExtents.IsFinite()
					||actor.halfExtents.x<=0||actor.halfExtents.y<=0||actor.halfExtents.z<=0)return false;
				// A discrete integration has already moved at the second boundary.
				// A deferred cast starts at the initial COM and moves only at CCD.
				const auto delta=FromJoltPosition(resolved.center-initial.center);
				const auto planned=FromJoltVector(integrated.active?integrated.velocity*dt:JPH::Vec3::sZero());
				const auto startCenter=FromJoltPosition(initial.center);
				const auto stopCenter=FromJoltPosition(resolved.center);
				if(!delta.IsFinite()||!planned.IsFinite()||!startCenter.IsFinite()||!stopCenter.IsFinite())return false;
				const double nativeTolerance=4.0*std::numeric_limits<float>::epsilon()*std::max({1.0,
					std::abs(double(startCenter.x)),std::abs(double(startCenter.y)),std::abs(double(startCenter.z)),
					std::abs(double(stopCenter.x)),std::abs(double(stopCenter.y)),std::abs(double(stopCenter.z))});
				const double plannedSquared=double(planned.x)*planned.x+double(planned.y)*planned.y+double(planned.z)*planned.z;
				double fraction=1.0;
				if(integrated.center!=resolved.center&&(!integrated.linearCast||integrated.center!=initial.center))return false;
				if(integrated.linearCast&&integrated.center==initial.center&&plannedSquared>nativeTolerance*nativeTolerance) {
					// Recover time traveled from the actual, completed cast displacement.
					// Reject an off-axis or beyond-range endpoint. The solver's later
					// correction is outside this measured physical segment.
					fraction=std::clamp((double(delta.x)*planned.x+double(delta.y)*planned.y+double(delta.z)*planned.z)/plannedSquared,0.0,1.0);
				}
				if(std::abs(delta.x-fraction*planned.x)>nativeTolerance||std::abs(delta.y-fraction*planned.y)>nativeTolerance
					||std::abs(delta.z-fraction*planned.z)>nativeTolerance)return false;
				const auto rotation=FromJoltRotation(integrated.rotation);
				const auto offset=integrated.rotation*actor.centerOffset;
				output.sweepStart={FromJoltPosition(initial.center-offset),rotation};
				output.sweepEnd={FromJoltPosition(resolved.center-offset),rotation};
				if(!output.sweepStart.IsFinite()||!output.sweepEnd.IsFinite())return false;
				output.worldHalfExtents=actor.halfExtents;
				output.sweepLinearVelocity=FromJoltVector(integrated.active?integrated.velocity:JPH::Vec3::sZero());
				output.sweepEndFraction=fraction;
				output.discontinuityBefore=output.pre.pose!=output.sweepStart;
				output.discontinuityAfter=output.post.pose!=output.sweepEnd;
				return true;
			}
		private:
			const JPH::PhysicsSystem& system;
			std::vector<Actor> actors;
			std::mutex boundaryMutex;
			std::size_t observed=0;
			bool ordered=true;
		};

		JPH::EMotionType ToJoltMotionType(PhysicsMotionType type) {
			switch(type) {
			case PhysicsMotionType::Static: return JPH::EMotionType::Static;
			case PhysicsMotionType::Dynamic: return JPH::EMotionType::Dynamic;
			case PhysicsMotionType::Kinematic: return JPH::EMotionType::Kinematic;
			}
			return JPH::EMotionType::Static;
		}

		JPH::EMotionQuality ToJoltMotionQuality(PhysicsMotionQuality quality) {
			return quality == PhysicsMotionQuality::LinearCast
				? JPH::EMotionQuality::LinearCast
				: JPH::EMotionQuality::Discrete;
		}

		bool IsUsableRotation(const PhysicsQuaternion& rotation) {
			if(!rotation.IsFinite()) return false;
			const float lengthSquared = rotation.x * rotation.x + rotation.y * rotation.y
				+ rotation.z * rotation.z + rotation.w * rotation.w;
			return lengthSquared > 1.0e-8F;
		}

		bool IsZero(const PhysicsVector3& value) {
			return value.x == 0.0F && value.y == 0.0F && value.z == 0.0F;
		}

		bool IsIdentity(const PhysicsQuaternion& value) {
			return value.x == 0.0F && value.y == 0.0F && value.z == 0.0F && value.w == 1.0F;
		}

		float Magnitude(JPH::Vec3Arg value) {
			return std::sqrt(value.LengthSq());
		}

		float Magnitude(JPH::Vector<2> value) {
			return std::sqrt(value[0] * value[0] + value[1] * value[1]);
		}

		bool IsUsableAxis(const PhysicsVector3& axis) {
			return axis.IsFinite() && axis.x * axis.x + axis.y * axis.y + axis.z * axis.z > 1.0e-8F;
		}

		JPH::Vec3 ToNormalizedJoltAxis(const PhysicsVector3& axis) {
			return ToJoltVector(axis).Normalized();
		}

		JPH::EMotorState ToJoltMotorState(PhysicsBackendMotorMode mode) {
			switch(mode) {
			case PhysicsBackendMotorMode::Velocity: return JPH::EMotorState::Velocity;
			case PhysicsBackendMotorMode::Position: return JPH::EMotorState::Position;
			case PhysicsBackendMotorMode::PositionAndVelocity: return JPH::EMotorState::PositionAndVelocity;
			case PhysicsBackendMotorMode::Off: break;
			}
			return JPH::EMotorState::Off;
		}

		JPH::SpringSettings ToJoltSpring(const PhysicsConstraintAxisSettings& axis) {
			return JPH::SpringSettings(axis.springUsesFrequency
				? JPH::ESpringMode::FrequencyAndDamping
				: JPH::ESpringMode::StiffnessAndDamping,
				axis.springEnabled ? axis.springFrequency : 0.0F,
				axis.springEnabled ? axis.springDamping : 0.0F);
		}

		void ConfigureJoltMotor(
			JPH::MotorSettings& motor,
			const PhysicsConstraintAxisSettings& axis,
			bool angular) {
			motor.mSpringSettings = JPH::SpringSettings(axis.springUsesFrequency
				? JPH::ESpringMode::FrequencyAndDamping
				: JPH::ESpringMode::StiffnessAndDamping,
				std::max(0.0F, axis.springFrequency), std::max(0.0F, axis.springDamping));
			if(std::isfinite(axis.motorMaximumForce) && axis.motorMaximumForce > 0.0F) {
				if(angular) motor.SetTorqueLimit(axis.motorMaximumForce);
				else motor.SetForceLimit(axis.motorMaximumForce);
			}
		}

		JPH::ShapeSettings::ShapeResult ShapeError(const char* message) {
			JPH::ShapeSettings::ShapeResult result;
			result.SetError(message);
			return result;
		}

		std::uint64_t CookedPayloadChecksum(const std::vector<std::byte>& payload) {
			std::uint64_t checksum = 14695981039346656037ULL;
			for(const std::byte value : payload) {
				checksum ^= static_cast<std::uint8_t>(value);
				checksum *= 1099511628211ULL;
			}
			return checksum;
		}

		bool ValidCookedPayloadMetadata(const PhysicsShapeRecipe& recipe) {
			return recipe.cookedPayload != nullptr && !recipe.cookedPayload->empty()
				&& recipe.cookedPayload->size() <= kMaximumCookedPayloadBytes
				&& recipe.cookedFormatFamily == kJoltCookFormatFamily
				&& recipe.cookedProvider == kJoltProviderName
				&& recipe.cookedProviderVersion == kJoltProviderVersion
				&& recipe.cookedProviderRevision == kJoltProviderRevision
				&& recipe.cookedFormatVersion == kJoltCookFormatVersion
				&& recipe.cookedPayloadChecksum != 0U
				&& recipe.cookedPayloadChecksum == CookedPayloadChecksum(*recipe.cookedPayload);
		}

		bool ValidShapeDimensions(const PhysicsShapeRecipe& recipe, float maximumExtent) {
			if(!recipe.dimensions.IsFinite() || !recipe.localCenter.IsFinite()
				|| !IsUsableRotation(recipe.localRotation)) {
				return false;
			}
			// Runtime packages may omit source vertices entirely. Exact compatibility
			// metadata and the envelope checksum are validated before this payload is
			// restored, so source geometry is not required for a cooked recipe.
			if(recipe.cookedPayload != nullptr && !recipe.cookedPayload->empty()) {
				return ValidCookedPayloadMetadata(recipe);
			}
			const auto positiveBounded = [maximumExtent](float value) {
				return std::isfinite(value) && value > 0.0F && value <= maximumExtent;
			};
			if(recipe.kind == PhysicsShapeKind::Compound) {
				return !recipe.children.empty() && recipe.children.size() <= 1024U;
			}
			switch(recipe.kind) {
			case PhysicsShapeKind::Box:
				return positiveBounded(recipe.dimensions.x)
					&& positiveBounded(recipe.dimensions.y)
					&& positiveBounded(recipe.dimensions.z);
			case PhysicsShapeKind::Sphere:
				return positiveBounded(recipe.dimensions.x);
			case PhysicsShapeKind::Capsule:
			case PhysicsShapeKind::Cylinder:
				return positiveBounded(recipe.dimensions.x)
					&& positiveBounded(recipe.dimensions.y)
					&& recipe.dimensions.y >= 2.0F * recipe.dimensions.x;
			case PhysicsShapeKind::TaperedCapsule:
				return positiveBounded(recipe.dimensions.x)
					&& positiveBounded(recipe.dimensions.y)
					&& positiveBounded(recipe.dimensions.z)
					&& recipe.dimensions.y >= recipe.dimensions.x + recipe.dimensions.z;
			case PhysicsShapeKind::ConvexHull:
				return recipe.points.size() >= 4U
					&& recipe.points.size() <= kMaximumCookVertices;
			case PhysicsShapeKind::Mesh:
				return !recipe.points.empty()
					&& recipe.points.size() <= kMaximumCookVertices
					&& recipe.indices.size() >= 3U
					&& recipe.indices.size() % 3U == 0U
					&& recipe.indices.size() / 3U <= kMaximumCookTriangles;
			case PhysicsShapeKind::HeightField:
				return recipe.terrainHeightField.has_value() && recipe.terrainHeightField->IsComplete();
			case PhysicsShapeKind::Compound:
				return true;
			}
			return false;
		}

		JPH::ShapeSettings::ShapeResult CreateRecipeShape(
			const PhysicsShapeRecipe& recipe,
			float maximumExtent,
			std::uint32_t depth,
			bool applyLocalTransform = true) {
			if(depth > 16U || !ValidShapeDimensions(recipe, maximumExtent)) {
				return ShapeError("The collider recipe has invalid dimensions, transform, or nesting depth.");
			}

			JPH::ShapeSettings::ShapeResult result;
			if(recipe.terrainHeightField && recipe.terrainHeightField->cookedCollision
				&& recipe.terrainHeightField->cookedCollision->recipeHash
					!= TerrainCollisionRecipeHash(*recipe.terrainHeightField))
				return ShapeError("Terrain cooked candidate no longer matches its immutable source geometry.");
			if(recipe.cookedPayload != nullptr && !recipe.cookedPayload->empty()) {
				// ShapeWithChildren is deliberately opaque to TerraEngine. Jolt restores
				// the provider graph while engine-owned metadata controls compatibility,
				// cache identity, scene-local placement, and subshape routing.
				std::string serialized(recipe.cookedPayload->size(), '\0');
				std::memcpy(serialized.data(), recipe.cookedPayload->data(), recipe.cookedPayload->size());
				std::istringstream bytes(serialized, std::ios::binary | std::ios::in);
				JPH::StreamInWrapper stream(bytes);
				JPH::Shape::IDToShapeMap shapes;
				JPH::Shape::IDToMaterialMap materials;
				result = JPH::Shape::sRestoreWithChildren(stream, shapes, materials);
				if(stream.IsFailed()) {
					return ShapeError("Jolt rejected a truncated or corrupt cooked shape payload.");
				}
			} else switch(recipe.kind) {
			case PhysicsShapeKind::Box:
				result = JPH::BoxShapeSettings(ToJoltVector(recipe.dimensions) * 0.5F).Create();
				break;
			case PhysicsShapeKind::Sphere:
				result = JPH::SphereShapeSettings(recipe.dimensions.x).Create();
				break;
			case PhysicsShapeKind::Capsule:
				result = JPH::CapsuleShapeSettings(
					0.5F * recipe.dimensions.y - recipe.dimensions.x,
					recipe.dimensions.x).Create();
				break;
			case PhysicsShapeKind::Cylinder:
				result = JPH::CylinderShapeSettings(
					0.5F * recipe.dimensions.y, recipe.dimensions.x).Create();
				break;
			case PhysicsShapeKind::TaperedCapsule:
				result = JPH::TaperedCapsuleShapeSettings(
					0.5F * (recipe.dimensions.y - recipe.dimensions.x - recipe.dimensions.z),
					recipe.dimensions.x, recipe.dimensions.z).Create();
				break;
			case PhysicsShapeKind::ConvexHull: {
				JPH::Array<JPH::Vec3> points;
				points.reserve(recipe.points.size());
				for(const PhysicsVector3& point : recipe.points) {
					if(!point.IsFinite()
						|| std::abs(point.x) > maximumExtent
						|| std::abs(point.y) > maximumExtent
						|| std::abs(point.z) > maximumExtent) {
						return ShapeError("A convex collider point is nonfinite or exceeds the configured extent.");
					}
					points.push_back(ToJoltVector(point));
				}
				result = JPH::ConvexHullShapeSettings(points).Create();
				break;
			}
			case PhysicsShapeKind::Mesh: {
				JPH::VertexList vertices;
				vertices.reserve(recipe.points.size());
				for(const PhysicsVector3& point : recipe.points) {
					if(!point.IsFinite()
						|| std::abs(point.x) > maximumExtent
						|| std::abs(point.y) > maximumExtent
						|| std::abs(point.z) > maximumExtent) {
						return ShapeError("A mesh collider vertex is nonfinite or exceeds the configured extent.");
					}
					vertices.emplace_back(point.x, point.y, point.z);
				}

				JPH::IndexedTriangleList triangles;
				triangles.reserve(recipe.indices.size() / 3U);
				for(std::size_t index = 0U; index < recipe.indices.size(); index += 3U) {
					const std::uint32_t first = recipe.indices[index];
					const std::uint32_t second = recipe.indices[index + 1U];
					const std::uint32_t third = recipe.indices[index + 2U];
					// Jolt's MeshShapeSettings constructor sanitizes immediately, so every
					// index must be checked before constructing it to prevent an OOB read.
					if(first >= vertices.size() || second >= vertices.size() || third >= vertices.size()) {
						return ShapeError("A mesh collider triangle references an out-of-range vertex.");
					}
					const PhysicsVector3& firstPoint = recipe.points[first];
					const PhysicsVector3& secondPoint = recipe.points[second];
					const PhysicsVector3& thirdPoint = recipe.points[third];
					const PhysicsVector3 firstEdge{
						secondPoint.x - firstPoint.x,
						secondPoint.y - firstPoint.y,
						secondPoint.z - firstPoint.z};
					const PhysicsVector3 secondEdge{
						thirdPoint.x - firstPoint.x,
						thirdPoint.y - firstPoint.y,
						thirdPoint.z - firstPoint.z};
					const PhysicsVector3 cross{
						firstEdge.y * secondEdge.z - firstEdge.z * secondEdge.y,
						firstEdge.z * secondEdge.x - firstEdge.x * secondEdge.z,
						firstEdge.x * secondEdge.y - firstEdge.y * secondEdge.x};
					const float doubledAreaSquared = cross.x * cross.x + cross.y * cross.y + cross.z * cross.z;
					if(!std::isfinite(doubledAreaSquared) || doubledAreaSquared <= 1.0e-12F) {
						return ShapeError("A mesh collider contains a zero-area triangle.");
					}
					const JPH::IndexedTriangle triangle(first, second, third, 0U,
						static_cast<JPH::uint>(index / 3U));
					if(triangle.IsDegenerate(vertices)) {
						return ShapeError("A mesh collider contains a degenerate triangle.");
					}
					triangles.push_back(triangle);
				}
				result = JPH::MeshShapeSettings(std::move(vertices), std::move(triangles)).Create();
				break;
			}
			case PhysicsShapeKind::HeightField: {
				if (!recipe.terrainHeightField.has_value() || !recipe.terrainHeightField->IsComplete())
					return ShapeError("Terrain heightfield recipe is incomplete.");
				const TerrainHeightFieldRecipe& terrain = *recipe.terrainHeightField;
				// A terrain area spans 256 cells, unlike a primitive's half extent.
				// Share one horizontal numeric bound between both representations so
				// an isolated hole cannot turn a valid 4-metre grid into a rejection.
				// The fourth-root limit leaves headroom for finite squared triangle
				// cross products (three components, each formed from two differences).
				const float horizontalSpan = 256.0F * terrain.sampleSpacingMetres;
				const float safeCoordinate = std::sqrt(std::sqrt(std::numeric_limits<float>::max() / 256.0F));
				if(!std::isfinite(horizontalSpan) || horizontalSpan > safeCoordinate)
					return ShapeError("Terrain collision horizontal span exceeds finite geometry arithmetic bounds.");
				// Heightfields and sparse-hole meshes admit the same authored heights.
				// Validate before selecting a representation so adding a hole cannot
				// change acceptance at the primitive collider's unrelated extent cap.
				for(const auto height : terrain.heightMillimetres) {
					const float y = terrain.heightDatumMetres + 0.001f * height;
					if(!std::isfinite(y) || std::abs(y) > safeCoordinate)
						return ShapeError("Terrain collision height exceeds finite geometry arithmetic bounds.");
				}
				JPH::Array<float> samples;
				// Jolt stores one material index per terrain cell.  Preserve the
				// provider-neutral uint16 identities through a sorted, stable local
				// palette instead of mutating materials on an existing heightfield.
				std::vector<std::uint16_t> palette = terrain.materialIndices;
				std::sort(palette.begin(), palette.end());
				palette.erase(std::unique(palette.begin(), palette.end()), palette.end());
				if(palette.size() > 256u) return ShapeError("Terrain heightfield uses more than Jolt's 256 material slots.");
				std::vector<std::uint8_t> materialIndices;
				JPH::PhysicsMaterialList materials;
				if(!palette.empty()) {
					materialIndices.resize(terrain.materialIndices.size()); materials.reserve(palette.size());
					for(std::size_t material = 0u; material < palette.size(); ++material)
						materials.push_back(new JPH::PhysicsMaterialSimple("Terrain material " + JPH::ConvertToString(palette[material]), JPH::Color::sGetDistinctColor(static_cast<JPH::uint>(material))));
					for(std::size_t cell = 0u; cell < terrain.materialIndices.size(); ++cell)
						materialIndices[cell] = static_cast<std::uint8_t>(std::lower_bound(palette.begin(), palette.end(), terrain.materialIndices[cell]) - palette.begin());
				}
				const auto disabledCell = [&terrain](std::uint32_t x, std::uint32_t z) {
					const auto cell = z * 256u + x;
					return (terrain.holeBits[cell / 8u] & (1u << (cell % 8u))) != 0u;
				};
				std::vector<std::uint8_t> missingSamples;
				bool exactSampleMask = true;
				if(std::any_of(terrain.holeBits.begin(), terrain.holeBits.end(), [](std::uint8_t bits) { return bits != 0u; })) {
					missingSamples.assign(TerrainHeightFieldRecipe::kSampleCount, 1u);
					bool hasEnabledCell = false;
					for(std::uint32_t z = 0u; z < 256u; ++z)
						for(std::uint32_t x = 0u; x < 256u; ++x) {
							if(disabledCell(x, z)) continue;
							hasEnabledCell = true;
							const auto a = z * 257u + x;
							// A sample may disappear ONLY when every adjacent in-grid
							// cell is disabled. Preserve all enabled cell endpoints.
							missingSamples[a] = missingSamples[a + 1u] = 0u;
							missingSamples[a + 257u] = missingSamples[a + 258u] = 0u;
						}
					if(!hasEnabledCell) { result = JPH::EmptyShapeSettings().Create(); break; }
					for(std::uint32_t z = 0u; z < 256u && exactSampleMask; ++z)
						for(std::uint32_t x = 0u; x < 256u; ++x) {
							const auto a = z * 257u + x;
							// Bundled Jolt uses (a,c,d) and (a,d,b), sharing NW/SE.
							// Verify BOTH actual triangles match the requested cell mask;
							// a surviving half-cell requires the exact mesh fallback.
							const bool lower = !missingSamples[a] && !missingSamples[a + 257u] && !missingSamples[a + 258u];
							const bool upper = !missingSamples[a] && !missingSamples[a + 258u] && !missingSamples[a + 1u];
							const bool enabled = !disabledCell(x, z);
							if(lower != enabled || upper != enabled) { exactSampleMask = false; break; }
						}
				}
				if(!exactSampleMask) {
					// A cell hole must remove exactly its two triangles. Jolt's missing
					// sample sentinel also removes adjacent cells, so sparse terrain uses
					// a bounded immutable mesh instead of destroying shared endpoints.
					static_assert(TerrainHeightFieldRecipe::kSampleCount <= 66049u);
					JPH::VertexList vertices;
					vertices.reserve(TerrainHeightFieldRecipe::kSampleCount);
					for(std::uint32_t z = 0u; z < 257u; ++z)
						for(std::uint32_t x = 0u; x < 257u; ++x) {
							const float y = terrain.heightDatumMetres + 0.001f * terrain.heightMillimetres[z * 257u + x];
							// Terrain uses its own finite arithmetic bound in both
							// representations, rather than a primitive half-extent.
							if(!std::isfinite(y) || std::abs(y) > safeCoordinate)
								return ShapeError("Terrain collision mesh exceeds the configured finite extent.");
							vertices.emplace_back(x * terrain.sampleSpacingMetres, y, z * terrain.sampleSpacingMetres);
						}
					JPH::IndexedTriangleList triangles;
					triangles.reserve(131072u);
					for(std::uint32_t z = 0u; z < 256u; ++z)
						for(std::uint32_t x = 0u; x < 256u; ++x) {
							const auto cell = z * 256u + x;
							if((terrain.holeBits[cell / 8u] & (1u << (cell % 8u))) != 0u) continue;
							const auto origin = z * 257u + x;
							const auto material = materialIndices.empty() ? 0u : materialIndices[cell];
							triangles.emplace_back(origin, origin + 257u, origin + 258u, material, cell * 2u);
							triangles.emplace_back(origin, origin + 258u, origin + 1u, material, cell * 2u + 1u);
						}
					// A one-sample partial area legitimately owns no complete cells. Keep
					// it empty rather than rejecting its whole root or inventing support.
					if(triangles.empty()) result = JPH::EmptyShapeSettings().Create();
					else result = JPH::MeshShapeSettings(std::move(vertices), std::move(triangles), materials).Create();
					break;
				}
				samples.reserve(terrain.heightMillimetres.size());
				for (std::uint32_t z = 0u; z < TerrainHeightFieldRecipe::kGridExtent; ++z)
					for (std::uint32_t x = 0u; x < TerrainHeightFieldRecipe::kGridExtent; ++x)
					{
						const std::size_t index = static_cast<std::size_t>(z) * TerrainHeightFieldRecipe::kGridExtent + x;
						// This verified sample mask removes both disabled-cell triangles
						// without removing any enabled cell's endpoints.
						const bool hole = !missingSamples.empty() && missingSamples[index] != 0u;
						samples.push_back(hole ? JPH::HeightFieldShapeConstants::cNoCollisionValue : static_cast<float>(terrain.heightMillimetres[index]));
					}
				JPH::HeightFieldShapeSettings heightField(
					samples.data(),
					JPH::Vec3(0.0f, terrain.heightDatumMetres, 0.0f),
					JPH::Vec3(terrain.sampleSpacingMetres, 0.001f, terrain.sampleSpacingMetres),
					TerrainHeightFieldRecipe::kGridExtent,
					materialIndices.empty() ? nullptr : materialIndices.data(),
					materials);
				// Terrain collision targets centimetre-scale agreement. Jolt compresses
				// each block independently, so retain its full 16-bit sample precision
				// and smallest supported block instead of accepting the 8-bit default.
				heightField.mBitsPerSample = 16u;
				heightField.mBlockSize = 2u;
				result = heightField.Create();
				break;
			}
			case PhysicsShapeKind::Compound: {
				JPH::StaticCompoundShapeSettings compound;
				for(const PhysicsShapeRecipe& child : recipe.children) {
					JPH::ShapeSettings::ShapeResult childResult = CreateRecipeShape(
						child, maximumExtent, depth + 1U, false);
					if(!childResult.IsValid()) return childResult;
					compound.AddShape(
						ToJoltVector(child.localCenter),
						ToJoltRotation(child.localRotation),
						childResult.Get().GetPtr(),
						child.subShapeKey);
				}
				result = compound.Create();
				break;
			}
			}

			if(!result.IsValid() || !applyLocalTransform
				|| (IsZero(recipe.localCenter) && IsIdentity(recipe.localRotation))) {
				if(result.IsValid()) {
					result.Get()->SetUserData((recipe.sensor ? (1ULL << 63U) : 0ULL)
						| static_cast<std::uint64_t>(recipe.subShapeKey));
				}
				return result;
			}
			result.Get()->SetUserData((recipe.sensor ? (1ULL << 63U) : 0ULL)
				| static_cast<std::uint64_t>(recipe.subShapeKey));
			JPH::ShapeSettings::ShapeResult transformed = JPH::RotatedTranslatedShapeSettings(
				ToJoltVector(recipe.localCenter),
				ToJoltRotation(recipe.localRotation),
				result.Get().GetPtr()).Create();
			if(transformed.IsValid()) transformed.Get()->SetUserData(result.Get()->GetUserData());
			return transformed;
		}

		std::uint64_t EncodeCollisionMetadata(
			std::uint8_t layer,
			std::uint32_t mask,
			PhysicsCombineMode friction,
			PhysicsCombineMode restitution) {
			return static_cast<std::uint64_t>(mask) << 32U
				| static_cast<std::uint64_t>(layer)
				| (static_cast<std::uint64_t>(friction) << 8U)
				| (static_cast<std::uint64_t>(restitution) << 10U);
		}

		PhysicsCombineMode DecodeCombineMode(std::uint64_t metadata, std::uint32_t shift) {
			return static_cast<PhysicsCombineMode>((metadata >> shift) & 0x3U);
		}

		float CombineMaterialValue(float left, float right, PhysicsCombineMode mode) {
			switch(mode) {
			case PhysicsCombineMode::Average: return 0.5F * (left + right);
			case PhysicsCombineMode::Minimum: return std::min(left, right);
			case PhysicsCombineMode::Multiply: return left * right;
			case PhysicsCombineMode::Maximum: return std::max(left, right);
			}
			return 0.5F * (left + right);
		}

		enum class RawPhysicsEventKind : std::uint8_t {
			Added,
			Persisted,
			Removed,
			Activated,
			Deactivated
		};

		// Provider callbacks may execute simultaneously on Jolt worker jobs. Raw
		// records contain only copyable provider IDs and numeric contact data; engine
		// object generations are resolved after Update has joined every worker.
		struct RawPhysicsEvent {
			RawPhysicsEventKind kind = RawPhysicsEventKind::Added;
			JPH::BodyID firstBody;
			JPH::BodyID secondBody;
			JPH::SubShapeID firstSubShape;
			JPH::SubShapeID secondSubShape;
			JPH::RVec3 point;
			JPH::Vec3 normal;
			JPH::Vec3 relativeVelocity;
			float penetration = 0.0F;
			PhysicsTick tick = 0U;
			bool sensor = false;
		};

		class TerraContactListener final
			: public JPH::ContactListener,
			  public JPH::BodyActivationListener {
		public:
			void Configure(std::size_t maximumEvents) {
				maximumEventsPerShard = std::max<std::size_t>(1U, maximumEvents / shards.size());
				maximumContactsPerShard = maximumEventsPerShard;
			}

			void BeginTick(PhysicsTick tick) noexcept {
				currentTick.store(tick, std::memory_order_release);
			}

			std::vector<RawPhysicsEvent> Drain(std::uint64_t& dropped) {
				std::vector<RawPhysicsEvent> result;
				for(Shard& shard : shards) {
					std::lock_guard lock(shard.mutex);
					result.insert(result.end(),
						std::make_move_iterator(shard.events.begin()),
						std::make_move_iterator(shard.events.end()));
					shard.events.clear();
				}
				dropped = droppedCount.exchange(0U, std::memory_order_acq_rel);
				return result;
			}

			void Clear() {
				for(Shard& shard : shards) {
					std::lock_guard lock(shard.mutex);
					shard.events.clear();
					shard.activeContacts.clear();
				}
				currentTick.store(0U, std::memory_order_release);
				droppedCount.store(0U, std::memory_order_release);
			}

			JPH::ValidateResult OnContactValidate(
				const JPH::Body& first,
				const JPH::Body& second,
				JPH::RVec3Arg,
				const JPH::CollideShapeResult&) override {
				const std::uint64_t firstMetadata = first.GetUserData();
				const std::uint64_t secondMetadata = second.GetUserData();
				const std::uint32_t firstMask = static_cast<std::uint32_t>(firstMetadata >> 32U);
				const std::uint32_t secondMask = static_cast<std::uint32_t>(secondMetadata >> 32U);
				const std::uint32_t firstLayer = static_cast<std::uint32_t>(firstMetadata & 0x1FU);
				const std::uint32_t secondLayer = static_cast<std::uint32_t>(secondMetadata & 0x1FU);
				return PhysicsSettings::LayersCanCollide(
					static_cast<std::uint8_t>(firstLayer), firstMask,
					static_cast<std::uint8_t>(secondLayer), secondMask)
					? JPH::ValidateResult::AcceptAllContactsForThisBodyPair
					: JPH::ValidateResult::RejectAllContactsForThisBodyPair;
			}

			void OnContactAdded(
				const JPH::Body& first,
				const JPH::Body& second,
				const JPH::ContactManifold& manifold,
				JPH::ContactSettings& settings) override {
				ApplyMaterial(first, second, manifold, settings);
				RecordContact(RawPhysicsEventKind::Added, first, second, manifold, settings.mIsSensor);
			}

			void OnContactPersisted(
				const JPH::Body& first,
				const JPH::Body& second,
				const JPH::ContactManifold& manifold,
				JPH::ContactSettings& settings) override {
				ApplyMaterial(first, second, manifold, settings);
				RecordContact(RawPhysicsEventKind::Persisted, first, second, manifold, settings.mIsSensor);
			}

			void OnContactRemoved(const JPH::SubShapeIDPair& pair) override {
				Shard& shard = shards[ShardIndex(pair.GetHash())];
				std::lock_guard lock(shard.mutex);
				RawPhysicsEvent event;
				const auto cached = shard.activeContacts.find(pair);
				if(cached != shard.activeContacts.end()) {
					event = cached->second;
					shard.activeContacts.erase(cached);
				} else {
					event.firstBody = pair.GetBody1ID();
					event.secondBody = pair.GetBody2ID();
					event.firstSubShape = pair.GetSubShapeID1();
					event.secondSubShape = pair.GetSubShapeID2();
				}
				event.kind = RawPhysicsEventKind::Removed;
				event.tick = currentTick.load(std::memory_order_acquire);
				PushLocked(shard, std::move(event));
			}

			void OnBodyActivated(const JPH::BodyID& bodyId, JPH::uint64) override {
				RecordActivation(RawPhysicsEventKind::Activated, bodyId);
			}

			void OnBodyDeactivated(const JPH::BodyID& bodyId, JPH::uint64) override {
				RecordActivation(RawPhysicsEventKind::Deactivated, bodyId);
			}

		private:
			struct Shard {
				std::mutex mutex;
				std::vector<RawPhysicsEvent> events;
				std::unordered_map<JPH::SubShapeIDPair, RawPhysicsEvent> activeContacts;
			};

			static constexpr std::size_t kShardCount = 16U;

			static std::size_t ShardIndex(std::uint64_t hash) noexcept {
				return static_cast<std::size_t>(hash % kShardCount);
			}

			void PushLocked(Shard& shard, RawPhysicsEvent event) {
				if(shard.events.size() >= maximumEventsPerShard) {
					droppedCount.fetch_add(1U, std::memory_order_relaxed);
					return;
				}
				shard.events.push_back(std::move(event));
			}

			void RecordContact(
				RawPhysicsEventKind kind,
				const JPH::Body& first,
				const JPH::Body& second,
				const JPH::ContactManifold& manifold,
				bool sensor) {
				RawPhysicsEvent event;
				event.kind = kind;
				event.firstBody = first.GetID();
				event.secondBody = second.GetID();
				event.firstSubShape = manifold.mSubShapeID1;
				event.secondSubShape = manifold.mSubShapeID2;
				event.point = manifold.mRelativeContactPointsOn1.empty()
					? manifold.mBaseOffset : manifold.GetWorldSpaceContactPointOn1(0U);
				event.normal = manifold.mWorldSpaceNormal;
				event.relativeVelocity = second.GetLinearVelocity() - first.GetLinearVelocity();
				event.penetration = manifold.mPenetrationDepth;
				event.tick = currentTick.load(std::memory_order_acquire);
				event.sensor = sensor;
				const JPH::SubShapeIDPair pair(
					event.firstBody, event.firstSubShape, event.secondBody, event.secondSubShape);
				Shard& shard = shards[ShardIndex(pair.GetHash())];
				std::lock_guard lock(shard.mutex);
				// Jolt may report Added followed by Persisted for LinearCast in one
				// update. Treat the duplicate Added as Stay to preserve one Enter.
				if(kind == RawPhysicsEventKind::Added && shard.activeContacts.contains(pair)) {
					event.kind = RawPhysicsEventKind::Persisted;
				}
				if(!shard.activeContacts.contains(pair)
					&& shard.activeContacts.size() >= maximumContactsPerShard) {
					droppedCount.fetch_add(1U, std::memory_order_relaxed);
					return;
				}
				shard.activeContacts.insert_or_assign(pair, event);
				PushLocked(shard, std::move(event));
			}

			void RecordActivation(RawPhysicsEventKind kind, const JPH::BodyID& bodyId) {
				RawPhysicsEvent event;
				event.kind = kind;
				event.firstBody = bodyId;
				event.tick = currentTick.load(std::memory_order_acquire);
				Shard& shard = shards[ShardIndex(bodyId.GetIndexAndSequenceNumber())];
				std::lock_guard lock(shard.mutex);
				PushLocked(shard, std::move(event));
			}

			static void ApplyMaterial(
				const JPH::Body& first,
				const JPH::Body& second,
				const JPH::ContactManifold& manifold,
				JPH::ContactSettings& settings) {
				const std::uint64_t firstMetadata = first.GetUserData();
				const std::uint64_t secondMetadata = second.GetUserData();
				// When materials disagree, the numerically stronger mode wins. This
				// deterministic precedence is provider-neutral and independent of body order.
				const PhysicsCombineMode frictionMode = static_cast<PhysicsCombineMode>(std::max(
					static_cast<std::uint8_t>(DecodeCombineMode(firstMetadata, 8U)),
					static_cast<std::uint8_t>(DecodeCombineMode(secondMetadata, 8U))));
				const PhysicsCombineMode restitutionMode = static_cast<PhysicsCombineMode>(std::max(
					static_cast<std::uint8_t>(DecodeCombineMode(firstMetadata, 10U)),
					static_cast<std::uint8_t>(DecodeCombineMode(secondMetadata, 10U))));
				settings.mCombinedFriction = std::max(0.0F, CombineMaterialValue(
					first.GetFriction(), second.GetFriction(), frictionMode));
				settings.mCombinedRestitution = std::max(0.0F, CombineMaterialValue(
					first.GetRestitution(), second.GetRestitution(), restitutionMode));
				const std::uint64_t firstSubShape = first.GetShape()->GetSubShapeUserData(manifold.mSubShapeID1);
				const std::uint64_t secondSubShape = second.GetShape()->GetSubShapeUserData(manifold.mSubShapeID2);
				settings.mIsSensor = settings.mIsSensor
					|| (firstSubShape & (1ULL << 63U)) != 0ULL
					|| (secondSubShape & (1ULL << 63U)) != 0ULL;
			}

			std::array<Shard, kShardCount> shards;
			std::size_t maximumEventsPerShard = 1024U;
			std::size_t maximumContactsPerShard = 1024U;
			std::atomic<PhysicsTick> currentTick{0U};
			std::atomic<std::uint64_t> droppedCount{0U};
		};

		template<typename Handle>
		std::uint64_t HandleKey(Handle handle) {
			return (static_cast<std::uint64_t>(handle.slotIndex) << 32U)
				| static_cast<std::uint64_t>(handle.slotGeneration);
		}

		bool HandleMatchesWorld(PhysicsWorldHandle world, PhysicsWorldHandle expected) {
			return world.IsValid() && world == expected;
		}

		template<typename Handle>
		bool HandleMatchesWorld(Handle handle, PhysicsWorldHandle expected) {
			return handle.IsValid()
				&& handle.worldId == expected.worldId
				&& handle.worldGeneration == expected.worldGeneration;
		}

		struct JoltRegistrationState {
			std::mutex mutex;
			std::uint32_t users = 0U;
			bool ownsFactory = false;
		};

		JoltRegistrationState& RegistrationState() {
			static JoltRegistrationState state;
			return state;
		}

		bool AcquireJoltTypes(std::string& message) {
			JoltRegistrationState& state = RegistrationState();
			std::lock_guard<std::mutex> lock(state.mutex);
			if(state.users == 0U) {
				if(JPH::Factory::sInstance != nullptr) {
					message = "Jolt Factory::sInstance is already owned outside TerraEngine.";
					return false;
				}
				JPH::Factory::sInstance = new JPH::Factory();
				state.ownsFactory = true;
				JPH::RegisterTypes();
			}
			++state.users;
			return true;
		}

		void ReleaseJoltTypes() {
			JoltRegistrationState& state = RegistrationState();
			std::lock_guard<std::mutex> lock(state.mutex);
			if(state.users == 0U) {
				return;
			}
			--state.users;
			if(state.users == 0U) {
				JPH::UnregisterTypes();
				if(state.ownsFactory) {
					delete JPH::Factory::sInstance;
					JPH::Factory::sInstance = nullptr;
					state.ownsFactory = false;
				}
			}
		}

		class TerraBroadPhaseLayerInterface final : public JPH::BroadPhaseLayerInterface {
		public:
			void Configure(const PhysicsSettings& settings) {
				broadPhaseLayerCount = 1U;
				for(std::uint32_t index = 0; index < kJoltObjectLayerCount; ++index) {
					const CollisionLayer& layer = settings.layers[index];
					objectToBroadPhase[layer.id] = JPH::BroadPhaseLayer(layer.broadPhaseGroup);
					broadPhaseLayerCount = std::max<std::uint32_t>(
						broadPhaseLayerCount, static_cast<std::uint32_t>(layer.broadPhaseGroup) + 1U);
				}
			}

			JPH::uint GetNumBroadPhaseLayers() const override {
				return broadPhaseLayerCount;
			}

			JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override {
				return layer < objectToBroadPhase.size()
					? objectToBroadPhase[layer]
					: JPH::cBroadPhaseLayerInvalid;
			}

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
			const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer) const override {
				return "TerraEngine Physics Group";
			}
#endif

		private:
			std::array<JPH::BroadPhaseLayer, kJoltObjectLayerCount> objectToBroadPhase{};
			std::uint32_t broadPhaseLayerCount = 1U;
		};

		class TerraObjectLayerPairFilter final : public JPH::ObjectLayerPairFilter {
		public:
			void Configure(const PhysicsSettings& settings) {
				enabled.fill(false);
				for(const CollisionLayer& layer : settings.layers) {
					enabled[layer.id] = layer.enabled;
				}
			}

			bool ShouldCollide(JPH::ObjectLayer left, JPH::ObjectLayer right) const override {
				// Per-body mask overrides cannot be represented by Jolt's 5-bit object
				// layer alone. Keep this broad filter conservative and perform the exact
				// symmetric mask test in TerraContactListener before contacts are accepted.
				return left < enabled.size() && right < enabled.size()
					&& enabled[left] && enabled[right];
			}

			std::array<bool, kJoltObjectLayerCount> enabled{};
		};

		// Jolt deliberately leaves virtual-character membership to the host. This
		// world-owned registry supplies that missing relationship while retaining
		// TerraEngine's symmetric layer and mask policy for every pair. Every method
		// is called under JoltPhysicsBackend::Impl::mutex because Jolt documents
		// virtual-character pair traversal as a serialized provider boundary.
		class TerraCharacterVsCharacterCollision final : public JPH::CharacterVsCharacterCollision {
		public:
			void Configure(const TerraObjectLayerPairFilter& configuredPairs) {
				pairs = &configuredPairs;
				characters.clear();
			}

			void Add(JPH::CharacterVirtual* character, std::uint8_t layer, std::uint32_t mask) {
				if(character == nullptr || layer >= kJoltObjectLayerCount) return;
				const auto found = std::find_if(characters.begin(), characters.end(),
					[character](const Entry& candidate) { return candidate.character == character; });
				if(found == characters.end()) characters.push_back({character, layer, mask});
			}

			void Remove(const JPH::CharacterVirtual* character) {
				characters.erase(std::remove_if(characters.begin(), characters.end(),
					[character](const Entry& candidate) { return candidate.character == character; }), characters.end());
			}

			void Clear() { characters.clear(); }

			void CollideCharacter(
				const JPH::CharacterVirtual* source,
				JPH::RMat44Arg sourceTransform,
				const JPH::CollideShapeSettings& sourceSettings,
				JPH::RVec3Arg baseOffset,
				JPH::CollideShapeCollector& collector) const override {
				const Entry* sourceEntry = Find(source);
				if(sourceEntry == nullptr) return;
				const JPH::Mat44 transform = sourceTransform.PostTranslated(-baseOffset).ToMat44();
				const JPH::Shape* sourceShape = source->GetShape();
				if(sourceShape == nullptr) return;
				const JPH::AABox sourceBounds = sourceShape->GetWorldSpaceBounds(transform, JPH::Vec3::sOne());
				for(const Entry& candidate : characters) {
					if(candidate.character == source || collector.ShouldEarlyOut() || !ShouldCollide(*sourceEntry, candidate)) continue;
					const JPH::Mat44 candidateTransform = candidate.character->GetCenterOfMassTransform().PostTranslated(-baseOffset).ToMat44();
					const JPH::Shape* candidateShape = candidate.character->GetShape();
					if(candidateShape == nullptr) continue;
					JPH::CollideShapeSettings settings = sourceSettings;
					settings.mMaxSeparationDistance = sourceSettings.mMaxSeparationDistance + candidate.character->GetCharacterPadding();
					JPH::AABox candidateBounds = candidateShape->GetWorldSpaceBounds(candidateTransform, JPH::Vec3::sOne());
					candidateBounds.ExpandBy(JPH::Vec3::sReplicate(settings.mMaxSeparationDistance));
					if(!sourceBounds.Overlaps(candidateBounds)) continue;
					collector.SetUserData(reinterpret_cast<JPH::uint64>(candidate.character));
					JPH::CollisionDispatch::sCollideShapeVsShape(sourceShape, candidateShape,
						JPH::Vec3::sOne(), JPH::Vec3::sOne(), transform, candidateTransform,
						JPH::SubShapeIDCreator(), JPH::SubShapeIDCreator(), settings, collector);
				}
				collector.SetUserData(0U);
			}

			void CastCharacter(
				const JPH::CharacterVirtual* source,
				JPH::RMat44Arg sourceTransform,
				JPH::Vec3Arg direction,
				const JPH::ShapeCastSettings& sourceSettings,
				JPH::RVec3Arg baseOffset,
				JPH::CastShapeCollector& collector) const override {
				const Entry* sourceEntry = Find(source);
				if(sourceEntry == nullptr) return;
				const JPH::Mat44 transform = sourceTransform.PostTranslated(-baseOffset).ToMat44();
				const JPH::Shape* sourceShape = source->GetShape();
				if(sourceShape == nullptr) return;
				const JPH::ShapeCast shapeCast(sourceShape, JPH::Vec3::sOne(), transform, direction);
				const JPH::Vec3 origin = shapeCast.mShapeWorldBounds.GetCenter();
				const JPH::Vec3 extents = shapeCast.mShapeWorldBounds.GetExtent()
					+ JPH::Vec3::sReplicate(sourceSettings.mExtraConvexRadius);
				for(const Entry& candidate : characters) {
					if(candidate.character == source || collector.ShouldEarlyOut() || !ShouldCollide(*sourceEntry, candidate)) continue;
					const JPH::Mat44 candidateTransform = candidate.character->GetCenterOfMassTransform().PostTranslated(-baseOffset).ToMat44();
					const JPH::Shape* candidateShape = candidate.character->GetShape();
					if(candidateShape == nullptr) continue;
					JPH::ShapeCastSettings settings = sourceSettings;
					settings.mExtraConvexRadius = sourceSettings.mExtraConvexRadius + candidate.character->GetCharacterPadding();
					JPH::AABox candidateBounds = candidateShape->GetWorldSpaceBounds(candidateTransform, JPH::Vec3::sOne());
					candidateBounds.ExpandBy(extents + JPH::Vec3::sReplicate(candidate.character->GetCharacterPadding()));
					if(!JPH::RayAABoxHits(origin, direction, candidateBounds.mMin, candidateBounds.mMax)) continue;
					collector.SetUserData(reinterpret_cast<JPH::uint64>(candidate.character));
					JPH::CollisionDispatch::sCastShapeVsShapeWorldSpace(shapeCast, settings, candidateShape,
						JPH::Vec3::sOne(), {}, candidateTransform, JPH::SubShapeIDCreator(), JPH::SubShapeIDCreator(), collector);
				}
				collector.SetUserData(0U);
			}

		private:
			struct Entry {
				JPH::CharacterVirtual* character = nullptr;
				std::uint8_t layer = 0U;
				std::uint32_t mask = 0U;
			};

			const Entry* Find(const JPH::CharacterVirtual* character) const {
				const auto found = std::find_if(characters.begin(), characters.end(),
					[character](const Entry& candidate) { return candidate.character == character; });
				return found != characters.end() ? &*found : nullptr;
			}

			bool ShouldCollide(const Entry& source, const Entry& candidate) const {
				return pairs != nullptr && source.layer < kJoltObjectLayerCount && candidate.layer < kJoltObjectLayerCount
					&& (source.mask & (1U << candidate.layer)) != 0U
					&& (candidate.mask & (1U << source.layer)) != 0U
					&& pairs->ShouldCollide(source.layer, candidate.layer);
			}

			const TerraObjectLayerPairFilter* pairs = nullptr;
			std::vector<Entry> characters;
		};

		// Virtual characters are kinematic gameplay actors: each actor owns its
		// motion intent, so a moving controller must not transfer its velocity into
		// a stationary controller merely because both touch during the same step.
		class TerraCharacterContactListener final : public JPH::CharacterContactListener {
		public:
			void OnCharacterContactAdded(
				const JPH::CharacterVirtual*, const JPH::CharacterContact&, JPH::CharacterContactSettings& settings) override {
				settings.mCanPushCharacter = false;
			}

			void OnCharacterContactPersisted(
				const JPH::CharacterVirtual*, const JPH::CharacterContact&, JPH::CharacterContactSettings& settings) override {
				settings.mCanPushCharacter = false;
			}
		};

		class TerraObjectVsBroadPhaseFilter final : public JPH::ObjectVsBroadPhaseLayerFilter {
		public:
			void Configure(
				const PhysicsSettings& settings,
				const TerraObjectLayerPairFilter& configuredPairFilter) {
				layerGroup.fill(0U);
				groupMembers.fill(0U);
				pairFilter = &configuredPairFilter;
				for(const CollisionLayer& layer : settings.layers) {
					layerGroup[layer.id] = layer.broadPhaseGroup;
					groupMembers[layer.broadPhaseGroup] |= (1U << layer.id);
				}
			}

			bool ShouldCollide(JPH::ObjectLayer objectLayer, JPH::BroadPhaseLayer broadPhaseLayer) const override {
				if(objectLayer >= kJoltObjectLayerCount || pairFilter == nullptr
					|| broadPhaseLayer.GetValue() >= groupMembers.size()) {
					return false;
				}
				std::uint32_t members = groupMembers[broadPhaseLayer.GetValue()];
				for(std::uint32_t candidate = 0U; candidate < kJoltObjectLayerCount; ++candidate) {
					if((members & (1U << candidate)) != 0U
						&& pairFilter->ShouldCollide(objectLayer, static_cast<JPH::ObjectLayer>(candidate))) {
						return true;
					}
				}
				return false;
			}

		private:
			std::array<std::uint8_t, kJoltObjectLayerCount> layerGroup{};
			std::array<std::uint32_t, kJoltObjectLayerCount> groupMembers{};
			const TerraObjectLayerPairFilter* pairFilter = nullptr;
		};

		class QueryObjectLayerFilter final : public JPH::ObjectLayerFilter {
		public:
			explicit QueryObjectLayerFilter(std::uint32_t mask)
				: mask(mask) {
			}

			bool ShouldCollide(JPH::ObjectLayer layer) const override {
				return layer < kJoltObjectLayerCount && (mask & (1U << layer)) != 0U;
			}

		private:
			std::uint32_t mask = 0U;
		};

		// Jolt's AllHitCollisionCollector grows without a caller-controlled bound.
		// This collector retains at most the calibrated 64 provider hits and, after
		// reaching capacity, replaces only a farther/worse hit. It deliberately does
		// not force early-out because a later broad-phase body may be closer.
		template<typename CollectorType>
		class BoundedHitCollector final : public CollectorType {
		public:
			using ResultType = typename CollectorType::ResultType;

			explicit BoundedHitCollector(std::size_t maximumHits)
				: maximumHits(std::clamp<std::size_t>(maximumHits, 1U, kPhysicsMaximumHitsPerQuery)) {
				hits.reserve(this->maximumHits);
			}

			void AddHit(const ResultType& hit) override {
				if(hits.size() < maximumHits) {
					hits.push_back(hit);
					return;
				}
				truncated = true;
				const auto worst = std::max_element(hits.begin(), hits.end(), [](const ResultType& left, const ResultType& right) {
					return left.GetEarlyOutFraction() < right.GetEarlyOutFraction();
				});
				if(worst != hits.end() && hit.GetEarlyOutFraction() < worst->GetEarlyOutFraction()) {
					*worst = hit;
				}
			}

			std::vector<ResultType> hits;
			bool truncated = false;

		private:
			std::size_t maximumHits = 1U;
		};

		// A single protected admission packet may invoke the established body-staging
		// routine repeatedly. This thread-local owner prevents recursive acquisition
		// of the backend mutex while the outer batch keeps concurrent callers out.
		thread_local JoltPhysicsBackend* batchAdmissionOwner = nullptr;
	}

	struct JoltPhysicsBackend::Impl {
		struct ShapeRecord {
			PhysicsShapeHandle handle;
			JPH::RefConst<JPH::Shape> shape;
			std::uint64_t stagingToken = 0U;
		};

		// Internal exact-step admission ledger, never a Water simulation clock.
		PhysicsWorldHandle forceLedgerWorld{};
		PhysicsTick latestCompletedStep=0,latestExternalAttempt=0;
		std::uint64_t kinematicUpdateSerial=0,kinematicAuthoritySerial=0;
		struct KinematicAuthority {
			std::uint64_t commandId=0,authoritySerial=0,nextUpdateSerial=0;
			PhysicsPose target,start;
			PhysicsQuaternion providerTargetRotation;
			PhysicsVector3 velocity,angularVelocity;
			float duration=0;
			bool continuation=false;
		};
		struct BodyRecord {
			PhysicsBodyHandle handle;
			TerraEngine::UUID objectId{};
			PhysicsGeneration objectGeneration = 0U;
			PhysicsGeneration componentGeneration = 0U;
			JPH::BodyID bodyId;
			float mass = 0.0F;
			PhysicsMotionType motionType = PhysicsMotionType::Static;
			std::uint8_t collisionLayer = 0U;
			std::uint32_t collisionMask = 0U;
			PhysicsCombineMode frictionCombine = PhysicsCombineMode::Average;
			PhysicsCombineMode restitutionCombine = PhysicsCombineMode::Maximum;
			bool sensor = false;
			bool fullyLocked = false;
			bool startAwake = true;
			bool enabled = true;
			bool added = false;
			std::uint64_t stagingToken = 0U;
			std::uint32_t stableIndex = 0U;
			std::optional<KinematicAuthority> kinematicAuthority;
			PhysicsBackendBodyState retainedState;
			PhysicsBodyStateChangeMask pendingChange = PhysicsBodyStateChangeMask::Created;
			bool hasRetainedState = false;
		};

		// Constraint and character pointers are strictly provider-private. Engine code
		// addresses them only through validated, generation-bearing handles.
		struct ConstraintRecord {
			PhysicsConstraintHandle handle;
			TerraEngine::UUID ownerObjectId{};
			PhysicsGeneration ownerObjectGeneration = 0U;
			PhysicsGeneration componentGeneration = 0U;
			TerraEngine::UUID recordId{};
			PhysicsGeneration recordGeneration = 0U;
			PhysicsConstraintKind kind = PhysicsConstraintKind::Fixed;
			PhysicsBodyHandle bodyA;
			PhysicsBodyHandle bodyB;
			// Gear records retain the engine handles of their hinge references so
			// unrelated hinge lifecycle operations are never blocked conservatively.
			PhysicsConstraintHandle gearConstraintA;
			PhysicsConstraintHandle gearConstraintB;
			JPH::Ref<JPH::Constraint> constraint;
			PhysicsGeneration resetGeneration = 1U;
			bool enabled = true;
			bool added = false;
			std::uint64_t stagingToken = 0U;
		};

		struct CharacterRecord {
			struct RootIntervalRecord {
				RootMotionIntervalReservation reservation;
				RootMotionInterval interval;
				PhysicsVector3 remainingTranslation;
				float remainingYawRadians = 0.0F;
				float remainingDurationSeconds = 0.0F;
				std::uint64_t firstTickResultSequence = 0U;
				std::uint64_t lastTickResultSequence = 0U;
				bool committed = false;
				bool adjustedByLimit = false;
				bool adjustedByCollision = false;
				bool sharedTickAttribution = false;
			};
			// Commands update this copied intent at their protected admission boundary.
			// AdvanceCharacters consumes the one-shot flags exactly once per fixed tick.
			struct PendingIntent {
				PhysicsVector3 desiredVelocity;
				PhysicsVector3 desiredFacing;
				float acceleration = 0.0F;
				float braking = 0.0F;
				float turnRate = 0.0F;
				bool hasFacing = false;
				std::uint64_t motionEpoch = 0U;
				CharacterMotionCommandSource source = CharacterMotionCommandSource::Legacy;
				PhysicsPose pose;
				float jumpSpeed = 0.0F;
				float resizeHeight = 0.0F;
				bool jumpRequested = false;
				bool resizeRequested = false;
				bool teleportRequested = false;
				bool recoverPenetration = true;
			};
			PhysicsCharacterHandle handle;
			TerraEngine::UUID objectId{};
			PhysicsGeneration objectGeneration = 0U;
			PhysicsGeneration componentGeneration = 0U;
			PhysicsShapeKind shapeKind = PhysicsShapeKind::Capsule;
			float radius = 0.0F;
			float height = 0.0F;
			PhysicsCharacterCreateRequest settings;
			std::unique_ptr<JPH::CharacterVirtual> character;
			PendingIntent intent;
			bool enabled = true;
			bool committed = false;
			std::uint64_t stagingToken = 0U;
			CharacterMotionLease lease;
			std::uint64_t lastLocomotionUpdateEpoch = 0U;
			// This is the locomotion contribution only, never gravity, platform
			// velocity, or a collision solver's realized physical velocity.
			PhysicsVector3 shapedPlanarVelocity;
			float remainingApproachDistanceMetres = -1.0F;
			float completedStepDuration = 0.0F;
			PhysicsVector3 requestedPlanarVelocity;
			PhysicsVector3 realizedDisplacement;
			float requestedYawRadians = 0.0F;
			float realizedYawRadians = 0.0F;
			// Root Y is authored one-shot motion. Keep the independently integrated
			// gravity/jump component so a blocked root sample cannot rebound on
			// the next unsupported step through Jolt's combined velocity.
			float physicalVerticalVelocity = 0.0F;
			bool motionDiscontinuity = true;
			// Fixed slots include reservations not yet made visible to stepping. A
			// cancelled ledger attempt releases only its own slot and terminal reserve.
			std::array<std::optional<RootIntervalRecord>, 8U> rootIntervals;
			RootMotionAnimatorIdentity lastCommittedRootAnimator;
			std::uint64_t lastCommittedRootEvaluationSequence = 0U;
			// A protected emergency clear seals this lease lifetime; an old
			// producer cannot submit a fresh root sample after its owner vanished.
			bool rootMotionSealed = false;
			std::optional<CharacterResizeObservation> latestResize;
		};

		struct StagingRecord {
			struct PreparedActivationPartition {
				JPH::EActivation activation = JPH::EActivation::DontActivate;
				std::vector<JPH::BodyID> bodyIds;
				JPH::BodyInterface::AddState addState = nullptr;
				bool prepared = false;
			};

			PhysicsWorldHandle world;
			std::vector<std::uint64_t> shapeKeys;
			std::vector<std::uint64_t> bodyKeys;
			std::vector<std::uint64_t> constraintKeys;
			std::vector<std::uint64_t> characterKeys;
			// Unconstrained body packets prepare broad-phase insertion on background
			// workers. Jolt may reorder each private ID array, which must remain intact
			// until the matching finalize or abort call on the protected boundary.
			std::vector<PreparedActivationPartition> preparedActivationPartitions;
		};

		Impl(ThreadPool& pool, JoltPhysicsBackendConfiguration configuration)
			: sharedPool(pool), configuration(configuration) {
		}

		PhysicsBackendResult CheckReady() const {
			if(!initialized) {
				return Rejected(PhysicsBackendErrorCode::InvalidState, "The Jolt backend is not initialized.");
			}
			if(!healthy.load(std::memory_order_acquire)) {
				return ProviderFailure("The Jolt backend is contained after a fatal provider failure.", true);
			}
			return Success();
		}

		static constexpr std::size_t kMaximumRootIntervals = 4096U;
		static constexpr std::size_t kMaximumRootResultRecords = 65536U;

		bool EnsureRootResultStorage() {
			if(!rootResults.empty()) return true;
			try {
				// Every admitted interval permanently reserves one terminal record.
				// Allocate the bounded ring before any root admission is visible.
				rootResults.resize(kMaximumRootResultRecords);
				return true;
			} catch(const std::bad_alloc&) {
				return false;
			}
		}

		std::uint64_t AppendRootResult(RootMotionResultRecord result) {
			if(rootResults.empty() || rootResultCount >= rootResults.size()) return 0U;
			if(nextRootResultSequence == 0U) return 0U;
			result.sequence = nextRootResultSequence++;
			rootResults[(rootResultHead + rootResultCount) % rootResults.size()] = std::move(result);
			++rootResultCount;
			return nextRootResultSequence - 1U;
		}

		void CancelRootIntervalsForRecord(CharacterRecord& character, RootMotionIntervalError reason) {
			for(auto& slot : character.rootIntervals) {
				if(!slot) continue;
				if(slot->committed) {
					RootMotionTerminalResult terminal;
					terminal.intervalId = slot->reservation.intervalId;
					terminal.animator = slot->interval.animator;
					terminal.ledger = slot->interval.ledger;
					terminal.disposition = RootMotionTerminalDisposition::Cancelled;
					terminal.reason = reason;
					terminal.firstTickResultSequence = slot->firstTickResultSequence;
					terminal.lastTickResultSequence = slot->lastTickResultSequence;
					terminal.sharedTickAttribution = slot->sharedTickAttribution;
					(void)AppendRootResult({0U, terminal});
				}
				slot.reset();
				if(liveRootIntervalCount > 0U) --liveRootIntervalCount;
			}
		}

		PhysicsBackendResult PreflightCharacterMotionLeasesLocked(
			std::span<const CharacterMotionLeaseChange> changes) const {
			const PhysicsBackendResult ready = CheckReady();
			if(!ready.Succeeded()) return ready;
			if(physicsSystem == nullptr) return Rejected(PhysicsBackendErrorCode::InvalidState,
				"The character lease world is not active.");
			if(changes.size() > 256U) return Rejected(PhysicsBackendErrorCode::CapacityExceeded,
				"A character lease batch exceeds its fixed maximum of 256 transitions.");
			std::unordered_set<std::uint64_t> seen;
			seen.reserve(changes.size());
			for(const CharacterMotionLeaseChange& change : changes) {
				const PhysicsCharacterCommandTarget& controller = change.next.controller;
				if(!seen.insert(HandleKey(controller.character)).second)
					return Rejected(PhysicsBackendErrorCode::InvalidArgument, "A controller appears twice in one lease batch.");
				const auto found = characters.find(HandleKey(controller.character));
				if(found == characters.end() || !found->second.committed || found->second.stagingToken != 0U
					|| found->second.lease.controller != controller) {
					return Rejected(PhysicsBackendErrorCode::StaleHandle, "The lease controller lifetime is stale.");
				}
				const CharacterMotionLeaseError error = ValidateCharacterMotionLeaseChange(change, found->second.lease);
				if(error != CharacterMotionLeaseError::None) {
					return Rejected(error == CharacterMotionLeaseError::OwnershipConflict
						? PhysicsBackendErrorCode::OwnershipConflict : PhysicsBackendErrorCode::InvalidArgument,
						"A character lease transition conflicts with the current controller authority.");
				}
			}
			return Success();
		}

		bool CheckProviderHealth() const {
			if(allocator == nullptr) {
				return healthy.load(std::memory_order_acquire);
			}
			const PhysicsAllocationDiagnostics diagnostics = allocator->Diagnostics();
			if(diagnostics.assertionFailures > assertionBaseline
				|| diagnostics.allocationFailures > allocationFailureBaseline) {
				healthy.store(false, std::memory_order_release);
			}
			return healthy.load(std::memory_order_acquire);
		}

		PhysicsBackendResult EnsureStaging(
			PhysicsBackendStagingToken& token,
			PhysicsWorldHandle requestedWorld) {
			if(!token.IsValid()) {
				std::uint64_t value = nextStagingToken++;
				if(value == 0U) value = nextStagingToken++;
				token = {requestedWorld, value};
				staging.emplace(value, StagingRecord{requestedWorld});
				return Success();
			}
			const auto found = staging.find(token.value);
			if(found == staging.end() || found->second.world != requestedWorld || token.world != requestedWorld) {
				return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The staging token does not belong to this world.");
			}
			return Success();
		}

		void AbortPreparedActivationPartitions(StagingRecord& record) {
			if(physicsSystem == nullptr) {
				record.preparedActivationPartitions.clear();
				return;
			}
			JPH::BodyInterface& bodyInterface = physicsSystem->GetBodyInterface();
			for(auto partition = record.preparedActivationPartitions.rbegin();
				partition != record.preparedActivationPartitions.rend(); ++partition) {
				if(!partition->prepared || partition->bodyIds.empty()) continue;
				bodyInterface.AddBodiesAbort(partition->bodyIds.data(),
					static_cast<int>(partition->bodyIds.size()), partition->addState);
				partition->prepared = false;
			}
			record.preparedActivationPartitions.clear();
		}

		bool NearlySame(PhysicsVector3 left, PhysicsVector3 right) {
			constexpr float epsilon = 1.0e-6F;
			return std::fabs(left.x - right.x) <= epsilon
				&& std::fabs(left.y - right.y) <= epsilon
				&& std::fabs(left.z - right.z) <= epsilon;
		}

		bool NearlySame(PhysicsPose left, PhysicsPose right) {
			constexpr float epsilon = 1.0e-6F;
			const float rotationDot = left.rotation.x * right.rotation.x
				+ left.rotation.y * right.rotation.y
				+ left.rotation.z * right.rotation.z
				+ left.rotation.w * right.rotation.w;
			return NearlySame(left.position, right.position)
				&& std::fabs(rotationDot) >= 1.0F - epsilon;
		}

		void RebuildBodyOrder() {
			bodyOrder.clear();
			bodyOrder.reserve(bodies.size());
			for(const auto& [key, body] : bodies) {
				if(body.added && body.stagingToken == 0U) bodyOrder.push_back(key);
			}
			std::sort(bodyOrder.begin(), bodyOrder.end());
			bodyOrderIndices.clear();
			bodyOrderIndices.reserve(bodyOrder.size());
			for(std::uint32_t index = 0U; index < bodyOrder.size(); ++index) {
				bodyOrderIndices[bodyOrder[index]] = index;
				auto body = bodies.find(bodyOrder[index]);
				if(body != bodies.end()) {
					body->second.stableIndex = index;
					body->second.retainedState.stableIndex = index;
				}
			}
			++bodyOrderGeneration;
			if(bodyOrderGeneration == 0U) ++bodyOrderGeneration;
		}

		void RebuildConstraintOrder() {
			constraintOrder.clear();
			constraintOrder.reserve(constraints.size());
			for(const auto& [key, constraint] : constraints) {
				if(constraint.stagingToken == 0U) constraintOrder.push_back(key);
			}
			std::sort(constraintOrder.begin(), constraintOrder.end());
		}

		void RebuildCharacterOrder() {
			characterOrder.clear();
			characterOrder.reserve(characters.size());
			for(const auto& [key, character] : characters) {
				if(character.stagingToken == 0U) characterOrder.push_back(key);
			}
			std::sort(characterOrder.begin(), characterOrder.end());
		}

		BodyRecord* FindBodyByObject(const TerraEngine::UUID& objectId) {
			const auto indexed = bodyObjectToKey.find(objectId);
			if(indexed == bodyObjectToKey.end()) return nullptr;
			const auto body = bodies.find(indexed->second);
			return body != bodies.end() && body->second.added ? &body->second : nullptr;
		}

		const BodyRecord* FindBodyByJoltId(JPH::BodyID bodyId) const {
			const auto indexed = bodyIdToKey.find(bodyId.GetIndexAndSequenceNumber());
			if(indexed == bodyIdToKey.end()) return nullptr;
			const auto body = bodies.find(indexed->second);
			return body != bodies.end() && body->second.bodyId == bodyId && body->second.added
				? &body->second : nullptr;
		}

		BodyRecord* FindBody(PhysicsBodyHandle handle) {
			if(!HandleMatchesWorld(handle, worldConfiguration.world)) return nullptr;
			auto found = bodies.find(HandleKey(handle));
			return found != bodies.end() && found->second.handle == handle ? &found->second : nullptr;
		}

		bool ReadWaterBodyState(const BodyRecord& body,PhysicsBackendBodyState& state) {
			auto& api=physicsSystem->GetBodyInterface();
			state={};state.handle=body.handle;state.objectId=body.objectId;state.objectGeneration=body.objectGeneration;
			state.componentGeneration=body.componentGeneration;state.stableIndex=body.stableIndex;state.motionType=body.motionType;state.mass=body.mass;
			state.fields=PhysicsBodyStateFieldMask::Pose|PhysicsBodyStateFieldMask::LinearVelocity|PhysicsBodyStateFieldMask::AngularVelocity|PhysicsBodyStateFieldMask::Mass;
			JPH::RVec3 position;JPH::Quat rotation;api.GetPositionAndRotation(body.bodyId,position,rotation);
			state.pose={FromJoltPosition(position),FromJoltRotation(rotation)};
			JPH::Vec3 linear,angular;api.GetLinearAndAngularVelocity(body.bodyId,linear,angular);
			state.linearVelocity=FromJoltVector(linear);state.angularVelocity=FromJoltVector(angular);
			state.waterCenterOfMassPosition=FromJoltPosition(api.GetCenterOfMassPosition(body.bodyId));
			state.waterCenterOfMassValid=state.waterCenterOfMassPosition.IsFinite();
			state.waterForcesSupported=body.added&&body.enabled&&body.motionType==PhysicsMotionType::Dynamic&&!body.fullyLocked;
			const auto shape=api.GetShape(body.bodyId);
			const JPH::Shape* leaf=shape.GetPtr();
			std::size_t depth=0;
			while(leaf&&leaf->GetType()==JPH::EShapeType::Decorated&&depth++<16)
				leaf=static_cast<const JPH::DecoratedShape*>(leaf)->GetInnerShape();
			// Jolt explicitly warns compound child overlap invalidates its volume.
			// Admit only a single convex leaf with volume-preserving/scale wrappers.
			if(leaf&&leaf->GetType()==JPH::EShapeType::Convex) {
				state.waterDisplacedVolumeCubicMetres=shape->GetVolume();
				// Keep the endpoints so Water can clip authored samples even for a collider whose mass center is offset.
				const auto bounds=shape->GetWorldSpaceBounds(api.GetCenterOfMassTransform(body.bodyId),JPH::Vec3::sOne());
				state.waterColliderMinYMetres=bounds.mMin.GetY();
				state.waterColliderMaxYMetres=bounds.mMax.GetY();
				state.waterVolumeValid=std::isfinite(state.waterDisplacedVolumeCubicMetres)&&state.waterDisplacedVolumeCubicMetres>0
					&&std::isfinite(state.waterColliderMinYMetres)&&std::isfinite(state.waterColliderMaxYMetres)
					&&state.waterColliderMinYMetres<state.waterColliderMaxYMetres;
			}
			return state.pose.IsFinite()&&state.linearVelocity.IsFinite()&&state.angularVelocity.IsFinite()&&state.waterCenterOfMassValid;
		}

		ConstraintRecord* FindConstraint(PhysicsConstraintHandle handle) {
			if(!HandleMatchesWorld(handle, worldConfiguration.world)) return nullptr;
			auto found = constraints.find(HandleKey(handle));
			return found != constraints.end() && found->second.handle == handle ? &found->second : nullptr;
		}

		PhysicsBackendResult BuildConstraint(
			const PhysicsConstraintCreateRequest& request,
			JPH::Ref<JPH::Constraint>& output) {
			if(!request.localFrameA.IsFinite() || !request.localFrameB.IsFinite()
				|| !IsUsableRotation(request.localFrameA.rotation) || !IsUsableRotation(request.localFrameB.rotation)
				|| !IsUsableAxis(request.axisA) || !IsUsableAxis(request.axisB)
				|| !IsUsableAxis(request.normalAxisA) || !IsUsableAxis(request.normalAxisB)
				|| request.ownerObjectId == TerraEngine::EMPTY_UUID || request.ownerObjectGeneration == 0U
				|| request.componentGeneration == 0U || request.recordId == TerraEngine::EMPTY_UUID
				|| request.recordGeneration == 0U || !std::isfinite(request.gearRatio) || request.gearRatio == 0.0F) {
				return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The constraint frame, identity, axis, or ratio is invalid.");
			}
			for(const PhysicsConstraintAxisSettings& axis : request.axes) {
				if(!std::isfinite(axis.minimum) || !std::isfinite(axis.maximum) || axis.minimum > axis.maximum
					|| !std::isfinite(axis.springFrequency) || axis.springFrequency < 0.0F
					|| !std::isfinite(axis.springDamping) || axis.springDamping < 0.0F
					|| !std::isfinite(axis.motorTargetPosition) || !std::isfinite(axis.motorTargetVelocity)
					|| !std::isfinite(axis.motorMaximumForce) || axis.motorMaximumForce < 0.0F) {
					return Rejected(PhysicsBackendErrorCode::InvalidArgument, "A constraint axis has invalid limits, spring, or motor settings.");
				}
			}
			// Jolt constraints do not own collision filtering. Connected collision is
			// therefore governed by the existing engine layer/mask policy; attempting
			// to mutate a body's shared Jolt collision group for one joint would make
			// unrelated constraints unsafe. The request is retained at the engine edge
			// for future pair-filter support without leaking a provider-only mechanism.

			BodyRecord* recordA = request.bodyA.IsValid() ? FindBody(request.bodyA) : nullptr;
			BodyRecord* recordB = request.bodyB.IsValid() ? FindBody(request.bodyB) : nullptr;
			if((request.bodyA.IsValid() && recordA == nullptr) || (request.bodyB.IsValid() && recordB == nullptr)
				|| (recordA == nullptr && recordB == nullptr) || (recordA != nullptr && recordB != nullptr && recordA == recordB)) {
				return Rejected(PhysicsBackendErrorCode::StaleHandle, "A constraint endpoint is stale, absent, or self-referential.");
			}

			JPH::Body* bodyA = &JPH::Body::sFixedToWorld;
			JPH::Body* bodyB = &JPH::Body::sFixedToWorld;
			// Constraint settings constructors may acquire Jolt's internal body locks.
			// This protected backend boundary already serializes lifecycle calls and
			// Step joins every Jolt job before returning, so the no-lock lookup is safe
			// here and avoids recursively acquiring PhysicsLock in the wrong order.
			const JPH::BodyLockInterfaceNoLock& bodyLookup = physicsSystem->GetBodyLockInterfaceNoLock();
			if(recordA != nullptr) {
				bodyA = bodyLookup.TryGetBody(recordA->bodyId);
				if(bodyA == nullptr) return Rejected(PhysicsBackendErrorCode::StaleHandle, "Jolt no longer owns constraint body A.");
			}
			if(recordB != nullptr) {
				bodyB = bodyLookup.TryGetBody(recordB->bodyId);
				if(bodyB == nullptr) return Rejected(PhysicsBackendErrorCode::StaleHandle, "Jolt no longer owns constraint body B.");
			}

			const JPH::RVec3 pointA = ToJoltPosition(request.localFrameA.position);
			const JPH::RVec3 pointB = ToJoltPosition(request.localFrameB.position);
			const JPH::Vec3 axisA = ToNormalizedJoltAxis(request.axisA);
			const JPH::Vec3 axisB = ToNormalizedJoltAxis(request.axisB);
			const JPH::Vec3 normalA = ToNormalizedJoltAxis(request.normalAxisA);
			const JPH::Vec3 normalB = ToNormalizedJoltAxis(request.normalAxisB);
			const PhysicsConstraintAxisSettings& primary = request.axes[0U];
			try {
				switch(request.kind) {
				case PhysicsConstraintKind::Fixed: {
					JPH::FixedConstraintSettings settings;
					settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = pointA; settings.mPoint2 = pointB;
					settings.mAxisX1 = ToJoltRotation(request.localFrameA.rotation) * JPH::Vec3::sAxisX();
					settings.mAxisY1 = ToJoltRotation(request.localFrameA.rotation) * JPH::Vec3::sAxisY();
					settings.mAxisX2 = ToJoltRotation(request.localFrameB.rotation) * JPH::Vec3::sAxisX();
					settings.mAxisY2 = ToJoltRotation(request.localFrameB.rotation) * JPH::Vec3::sAxisY();
					output = settings.Create(*bodyA, *bodyB); break;
				}
				case PhysicsConstraintKind::Point: {
					JPH::PointConstraintSettings settings; settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = pointA; settings.mPoint2 = pointB; output = settings.Create(*bodyA, *bodyB); break;
				}
				case PhysicsConstraintKind::Distance: {
					JPH::DistanceConstraintSettings settings; settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = pointA; settings.mPoint2 = pointB;
					if(primary.limitEnabled) { settings.mMinDistance = primary.minimum; settings.mMaxDistance = primary.maximum; }
					settings.mLimitsSpringSettings = ToJoltSpring(primary); output = settings.Create(*bodyA, *bodyB); break;
				}
				case PhysicsConstraintKind::Hinge: {
					JPH::HingeConstraintSettings settings; settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = pointA; settings.mPoint2 = pointB; settings.mHingeAxis1 = axisA; settings.mHingeAxis2 = axisB;
					settings.mNormalAxis1 = normalA; settings.mNormalAxis2 = normalB;
					if(primary.limitEnabled) { settings.mLimitsMin = primary.minimum; settings.mLimitsMax = primary.maximum; }
					settings.mLimitsSpringSettings = ToJoltSpring(primary); ConfigureJoltMotor(settings.mMotorSettings, primary, true);
					auto* hinge = static_cast<JPH::HingeConstraint*>(settings.Create(*bodyA, *bodyB));
					hinge->SetMotorState(ToJoltMotorState(primary.motorMode)); hinge->SetTargetAngle(primary.motorTargetPosition); hinge->SetTargetAngularVelocity(primary.motorTargetVelocity); output = hinge; break;
				}
				case PhysicsConstraintKind::Slider: {
					JPH::SliderConstraintSettings settings; settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = pointA; settings.mPoint2 = pointB; settings.mSliderAxis1 = axisA; settings.mSliderAxis2 = axisB;
					settings.mNormalAxis1 = normalA; settings.mNormalAxis2 = normalB;
					if(primary.limitEnabled) { settings.mLimitsMin = primary.minimum; settings.mLimitsMax = primary.maximum; }
					settings.mLimitsSpringSettings = ToJoltSpring(primary); ConfigureJoltMotor(settings.mMotorSettings, primary, false);
					auto* slider = static_cast<JPH::SliderConstraint*>(settings.Create(*bodyA, *bodyB));
					slider->SetMotorState(ToJoltMotorState(primary.motorMode)); slider->SetTargetPosition(primary.motorTargetPosition); slider->SetTargetVelocity(primary.motorTargetVelocity); output = slider; break;
				}
				case PhysicsConstraintKind::Cone: {
					JPH::ConeConstraintSettings settings; settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPoint1 = pointA; settings.mPoint2 = pointB; settings.mTwistAxis1 = axisA; settings.mTwistAxis2 = axisB;
					settings.mHalfConeAngle = primary.limitEnabled ? primary.maximum : std::numbers::pi_v<float>; output = settings.Create(*bodyA, *bodyB); break;
				}
				case PhysicsConstraintKind::SwingTwist: {
					JPH::SwingTwistConstraintSettings settings; settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPosition1 = pointA; settings.mPosition2 = pointB; settings.mTwistAxis1 = axisA; settings.mTwistAxis2 = axisB;
					settings.mPlaneAxis1 = normalA; settings.mPlaneAxis2 = normalB;
					settings.mNormalHalfConeAngle = request.axes[0].limitEnabled ? request.axes[0].maximum : std::numbers::pi_v<float>;
					settings.mPlaneHalfConeAngle = request.axes[1].limitEnabled ? request.axes[1].maximum : std::numbers::pi_v<float>;
					settings.mTwistMinAngle = request.axes[2].limitEnabled ? request.axes[2].minimum : -std::numbers::pi_v<float>;
					settings.mTwistMaxAngle = request.axes[2].limitEnabled ? request.axes[2].maximum : std::numbers::pi_v<float>;
					ConfigureJoltMotor(settings.mSwingMotorSettings, request.axes[0], true); ConfigureJoltMotor(settings.mTwistMotorSettings, request.axes[2], true);
					auto* swing = static_cast<JPH::SwingTwistConstraint*>(settings.Create(*bodyA, *bodyB));
					swing->SetSwingMotorState(ToJoltMotorState(request.axes[0].motorMode)); swing->SetTwistMotorState(ToJoltMotorState(request.axes[2].motorMode));
					swing->SetTargetAngularVelocityCS(JPH::Vec3(request.axes[2].motorTargetVelocity, request.axes[0].motorTargetVelocity, request.axes[1].motorTargetVelocity)); output = swing; break;
				}
				case PhysicsConstraintKind::SixDegreesOfFreedom: {
					JPH::SixDOFConstraintSettings settings; settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM;
					settings.mPosition1 = pointA; settings.mPosition2 = pointB;
					settings.mAxisX1 = axisA; settings.mAxisY1 = normalA; settings.mAxisX2 = axisB; settings.mAxisY2 = normalB;
					for(int index = 0; index < JPH::SixDOFConstraintSettings::EAxis::Num; ++index) {
						const auto axis = static_cast<JPH::SixDOFConstraintSettings::EAxis>(index); const auto& source = request.axes[static_cast<std::size_t>(index)];
						if(source.limitEnabled) settings.SetLimitedAxis(axis, source.minimum, source.maximum); else settings.MakeFreeAxis(axis);
						ConfigureJoltMotor(settings.mMotorSettings[index], source, index >= 3);
						if(index < 3) settings.mLimitsSpringSettings[index] = ToJoltSpring(source);
					}
					auto* six = static_cast<JPH::SixDOFConstraint*>(settings.Create(*bodyA, *bodyB));
					for(int index = 0; index < JPH::SixDOFConstraintSettings::EAxis::Num; ++index) six->SetMotorState(static_cast<JPH::SixDOFConstraint::EAxis>(index), ToJoltMotorState(request.axes[static_cast<std::size_t>(index)].motorMode));
					six->SetTargetPositionCS(JPH::Vec3(request.axes[0].motorTargetPosition, request.axes[1].motorTargetPosition, request.axes[2].motorTargetPosition));
					six->SetTargetVelocityCS(JPH::Vec3(request.axes[0].motorTargetVelocity, request.axes[1].motorTargetVelocity, request.axes[2].motorTargetVelocity));
					six->SetTargetAngularVelocityCS(JPH::Vec3(request.axes[3].motorTargetVelocity, request.axes[4].motorTargetVelocity, request.axes[5].motorTargetVelocity)); output = six; break;
				}
				case PhysicsConstraintKind::Gear: {
					ConstraintRecord* first = FindConstraint(request.gearConstraintA); ConstraintRecord* second = FindConstraint(request.gearConstraintB);
					if(first == nullptr || second == nullptr || first->kind != PhysicsConstraintKind::Hinge || second->kind != PhysicsConstraintKind::Hinge) return Rejected(PhysicsBackendErrorCode::Unsupported, "A Jolt gear requires two live hinge constraints.");
					JPH::GearConstraintSettings settings; settings.mSpace = JPH::EConstraintSpace::LocalToBodyCOM; settings.mHingeAxis1 = axisA; settings.mHingeAxis2 = axisB; settings.mRatio = request.gearRatio;
					auto* gear = static_cast<JPH::GearConstraint*>(settings.Create(*bodyA, *bodyB)); gear->SetConstraints(first->constraint, second->constraint); output = gear; break;
				}
				}
			} catch(const std::exception& exception) {
				return ProviderFailure(std::string("Jolt constraint creation failed: ") + exception.what());
			}
			return output != nullptr ? Success() : ProviderFailure("Jolt did not create the requested constraint.");
		}

		PhysicsEventParticipant MakeEventParticipant(
			const BodyRecord& body,
			JPH::SubShapeID subShape) const {
			PhysicsEventParticipant participant;
			participant.objectId = body.objectId;
			participant.objectGeneration = body.objectGeneration;
			participant.componentGeneration = body.componentGeneration;
			// The initial body registry has one stable collider-set owner per object.
			// SubshapeId distinguishes records inside compounds until the richer
			// collider-record registry exposes its authored UUID directly.
			participant.colliderRecordId = body.objectId;
			participant.recordGeneration = body.componentGeneration;
			participant.body = body.handle;
			participant.subshapeId = subShape.GetValue();
			participant.collisionLayer = body.collisionLayer;
			return participant;
		}

		void ConvertRawEvents(std::vector<RawPhysicsEvent> raw, std::uint64_t dropped) {
			droppedEvents += dropped;
			const std::size_t maximumPending = std::max<std::size_t>(
				4096U, static_cast<std::size_t>(worldConfiguration.maximumContactConstraints) * 4U);
			for(const RawPhysicsEvent& source : raw) {
				const BodyRecord* first = FindBodyByJoltId(source.firstBody);
				if(first == nullptr || source.tick == 0U) {
					++droppedEvents;
					continue;
				}
				PhysicsEvent event;
				event.world = worldConfiguration.world;
				event.tick = source.tick;
				event.first = MakeEventParticipant(*first, source.firstSubShape);
				event.point = FromJoltPosition(source.point);
				event.normal = FromJoltVector(source.normal);
				event.relativeVelocity = FromJoltVector(source.relativeVelocity);
				event.penetration = source.penetration;

				if(source.kind == RawPhysicsEventKind::Activated
					|| source.kind == RawPhysicsEventKind::Deactivated) {
					event.type = source.kind == RawPhysicsEventKind::Activated
						? PhysicsEventType::Activated : PhysicsEventType::Slept;
					event.hasSecondParticipant = false;
					if(event.IsFinite() && pendingEvents.size() < maximumPending) {
						pendingEvents.push_back(std::move(event));
					} else {
						++droppedEvents;
					}
					continue;
				}

				const BodyRecord* second = FindBodyByJoltId(source.secondBody);
				if(second == nullptr) {
					++droppedEvents;
					continue;
				}
				event.second = MakeEventParticipant(*second, source.secondSubShape);
				const bool sensor = source.sensor || first->sensor || second->sensor;
				switch(source.kind) {
				case RawPhysicsEventKind::Added:
					event.type = sensor ? PhysicsEventType::TriggerEnter : PhysicsEventType::CollisionEnter;
					break;
				case RawPhysicsEventKind::Persisted:
					event.type = sensor ? PhysicsEventType::TriggerStay : PhysicsEventType::CollisionStay;
					break;
				case RawPhysicsEventKind::Removed:
					event.type = sensor ? PhysicsEventType::TriggerExit : PhysicsEventType::CollisionExit;
					break;
				default:
					continue;
				}
				if(event.IsFinite() && pendingEvents.size() < maximumPending) {
					pendingEvents.push_back(event);
				} else {
					++droppedEvents;
					continue;
				}
				// A contact summary accompanies physical enter/stay records. Triggers
				// intentionally publish only their transition because they do not solve.
				if(!sensor && source.kind != RawPhysicsEventKind::Removed) {
					event.type = PhysicsEventType::Contact;
					if(pendingEvents.size() < maximumPending) pendingEvents.push_back(std::move(event));
					else ++droppedEvents;
				}
			}
		}

		void PublishCommandTransitions(PhysicsTick tick, std::size_t firstNewEvent) {
			const std::size_t maximumPending = std::max<std::size_t>(
				4096U, static_cast<std::size_t>(worldConfiguration.maximumContactConstraints) * 4U);
			for(const auto& [bodyKey, type] : pendingCommandTransitions) {
				const auto body = bodies.find(bodyKey);
				if(body == bodies.end() || !body->second.added) continue;
				const bool providerAlreadyReported = std::any_of(
					pendingEvents.begin() + std::min(firstNewEvent, pendingEvents.size()),
					pendingEvents.end(), [&](const PhysicsEvent& event) {
						return event.type == type && event.first.body == body->second.handle;
					});
				if(providerAlreadyReported) continue;
				PhysicsEvent event;
				event.type = type;
				event.world = worldConfiguration.world;
				event.tick = tick;
				event.first = MakeEventParticipant(body->second, {});
				event.hasSecondParticipant = false;
				if(event.IsFinite() && pendingEvents.size() < maximumPending) {
					pendingEvents.push_back(std::move(event));
				} else {
					++droppedEvents;
				}
			}
			pendingCommandTransitions.clear();
		}

		ThreadPool& sharedPool;
		JoltPhysicsBackendConfiguration configuration;
		std::unique_ptr<PhysicsAllocatorAdapter> allocator;
		std::unique_ptr<PhysicsJobAdapter> jobAdapter;
		std::unique_ptr<JPH::TempAllocatorImpl> temporaryAllocator;
		std::unique_ptr<JPH::PhysicsSystem> physicsSystem;
		TerraBroadPhaseLayerInterface broadPhaseLayers;
		TerraObjectLayerPairFilter objectPairFilter;
		TerraObjectVsBroadPhaseFilter objectVsBroadPhaseFilter;
		TerraCharacterVsCharacterCollision characterCollisions;
		TerraCharacterContactListener characterContactListener;
		PhysicsBackendWorldConfiguration worldConfiguration;
		std::unordered_map<std::uint64_t, ShapeRecord> shapes;
		// Recipes with the same nonzero stable hash share one immutable provider
		// shape. The snapshot hash covers every child and local transform.
		std::unordered_map<std::uint64_t, JPH::Ref<JPH::Shape>> shapeCache;
		std::unordered_map<std::uint64_t, BodyRecord> bodies;
		// Membership changes rebuild this compact deterministic order once. Fixed
		// steps reuse it directly and never sort the complete world per extraction.
		std::vector<std::uint64_t> bodyOrder;
		std::unordered_map<std::uint64_t, std::uint32_t> bodyOrderIndices;
		std::uint64_t bodyOrderGeneration = 1U;
		// Only bodies changed outside ordinary active simulation need an engine-owned
		// membership set. Jolt already owns the authoritative active-body list, so an
		// incremental extraction visits active plus dirty bodies without scanning the
		// complete stable body order.
		std::unordered_set<std::uint64_t> dirtyBodyKeys;
		JPH::BodyIDVector activeBodiesScratch;
		std::vector<PhysicsBodyHandle> pendingRemovedBodies;
		std::unordered_map<std::uint64_t, ConstraintRecord> constraints;
		std::unordered_map<std::uint64_t, CharacterRecord> characters;
		// This fixed ring never discards an unacknowledged tick or terminal result.
		// Active intervals reserve one terminal slot against its free space.
		std::vector<RootMotionResultRecord> rootResults;
		std::size_t rootResultHead = 0U;
		std::size_t rootResultCount = 0U;
		std::size_t liveRootIntervalCount = 0U;
		std::uint64_t nextRootIntervalSequence = 1U;
		std::uint64_t nextRootReservationGeneration = 1U;
		std::uint64_t nextRootResultSequence = 1U;
		bool rootStepCapacityAvailable = true;
		// Provider maps retain O(1) handle lookup, while these compact membership
		// orders make fixed-step extraction deterministic without sorting every tick.
		std::vector<std::uint64_t> constraintOrder;
		std::vector<std::uint64_t> characterOrder;
		// Query filters and callback publication resolve provider IDs frequently.
		// This O(1) index avoids an O(body-count) scan for every hit/contact.
		std::unordered_map<std::uint32_t, std::uint64_t> bodyIdToKey;
		std::unordered_map<TerraEngine::UUID, std::uint64_t> bodyObjectToKey;
		std::unordered_map<std::uint64_t, StagingRecord> staging;
		std::uint64_t nextStagingToken = 1U;
		std::uint64_t assertionBaseline = 0U;
		std::uint64_t allocationFailureBaseline = 0U;
		TerraContactListener contactListener;
		std::vector<PhysicsEvent> pendingEvents;
		// Jolt does not promise activation-listener callbacks for an explicit
		// ActivateBody/DeactivateBody call. Retain the command transition until the
		// next step, then publish it only if the provider did not report the same edge.
		std::unordered_map<std::uint64_t, PhysicsEventType> pendingCommandTransitions;
		std::uint64_t droppedEvents = 0U;
		PhysicsTick lastEventDrainTick = 0U;
		// A lease owns only stable engine keys and copied event values. Provider
		// membership stays live until the protected publisher acknowledges this
		// exact token, which makes a rejected publication safe to retry.
		struct PendingExtractionLease {
			PhysicsBackendExtractionToken token;
			std::vector<std::uint64_t> bodyKeys;
			bool includesRemovedBodies = false;
			bool includesEvents = false;
			std::size_t removedBodyCount = 0U;
			std::size_t eventCount = 0U;
		};
		std::unordered_map<std::uint64_t, PendingExtractionLease> extractionLeases;
		std::uint64_t nextExtractionToken = 1U;
		bool typesRegistered = false;
		bool initialized = false;
		mutable std::atomic<bool> healthy{true};
		mutable std::shared_mutex mutex;
	};

	JoltPhysicsBackend::JoltPhysicsBackend(
		ThreadPool& sharedPool,
		JoltPhysicsBackendConfiguration configuration)
		: impl(new Impl(sharedPool, configuration)) {
	}

	JoltPhysicsBackend::~JoltPhysicsBackend() {
		(void)Shutdown();
		delete impl;
	}

	PhysicsBackendResult JoltPhysicsBackend::Initialize() {
		std::lock_guard lock(impl->mutex);
		if(impl->initialized) {
			return Success("The Jolt backend was already initialized.");
		}
		try {
			impl->allocator = std::make_unique<PhysicsAllocatorAdapter>();
			if(!impl->allocator->IsInstalled()) {
				impl->allocator.reset();
				return ProviderFailure("TerraEngine could not install the Jolt allocation callbacks.", true);
			}
			std::string registrationError;
			if(!AcquireJoltTypes(registrationError)) {
				impl->allocator.reset();
				return ProviderFailure(std::move(registrationError), true);
			}
			impl->typesRegistered = true;
			if(impl->configuration.temporaryAllocatorBytes < 1024U * 1024U) {
				impl->configuration.temporaryAllocatorBytes = 1024U * 1024U;
			}
			impl->temporaryAllocator = std::make_unique<JPH::TempAllocatorImpl>(
				impl->configuration.temporaryAllocatorBytes);
			impl->jobAdapter = std::make_unique<PhysicsJobAdapter>(
				impl->sharedPool,
				PhysicsJobAdapterConfig{
					impl->configuration.maximumPhysicsWorkers,
					impl->configuration.maximumBarriers,
					impl->configuration.maximumJobs});
			const PhysicsAllocationDiagnostics diagnostics = impl->allocator->Diagnostics();
			impl->assertionBaseline = diagnostics.assertionFailures;
			impl->allocationFailureBaseline = diagnostics.allocationFailures;
			impl->healthy.store(true, std::memory_order_release);
			impl->initialized = true;
			return Success("Jolt Physics 5.6 initialized through TerraEngine adapters.");
		} catch(const std::exception& exception) {
			impl->healthy.store(false, std::memory_order_release);
			impl->jobAdapter.reset();
			impl->temporaryAllocator.reset();
			if(impl->typesRegistered) {
				ReleaseJoltTypes();
				impl->typesRegistered = false;
			}
			impl->allocator.reset();
			return ProviderFailure(std::string("Jolt initialization failed: ") + exception.what(), true);
		} catch(...) {
			impl->healthy.store(false, std::memory_order_release);
			impl->jobAdapter.reset();
			impl->temporaryAllocator.reset();
			if(impl->typesRegistered) {
				ReleaseJoltTypes();
				impl->typesRegistered = false;
			}
			impl->allocator.reset();
			return ProviderFailure("Jolt initialization failed with an unknown exception.", true);
		}
	}

	PhysicsBackendResult JoltPhysicsBackend::Shutdown() {
		std::lock_guard lock(impl->mutex);
		if(!impl->initialized && impl->allocator == nullptr) {
			return Success("The Jolt backend was already shut down.");
		}

		if(impl->physicsSystem != nullptr) {
			// Listeners are detached before provider records are destroyed. Update has
			// already joined through the shared job adapter, so no late callback can
			// append to the bounded collector during teardown.
			impl->physicsSystem->SetContactListener(nullptr);
			impl->physicsSystem->SetBodyActivationListener(nullptr);
			// Constraints retain body references, so remove them before bodies. Virtual
			// characters retain PhysicsSystem state and must die before that system.
			for(auto& [key, constraint] : impl->constraints) {
				(void)key;
				if(constraint.added) impl->physicsSystem->RemoveConstraint(constraint.constraint);
			}
			impl->characterCollisions.Clear();
			impl->characters.clear();
			impl->constraints.clear();
			for(auto& [key, body] : impl->bodies) {
				(void)key;
				if(body.added) impl->physicsSystem->GetBodyInterface().RemoveBody(body.bodyId);
				impl->physicsSystem->GetBodyInterface().DestroyBody(body.bodyId);
			}
		}
		impl->bodies.clear();
		impl->bodyOrder.clear();
		impl->bodyOrderIndices.clear();
		impl->dirtyBodyKeys.clear();
		impl->activeBodiesScratch.clear();
		// JPH::Array frees through Jolt's allocator callback. Release its retained
		// capacity while that callback and the backend allocator are still alive.
		impl->activeBodiesScratch.shrink_to_fit();
		impl->pendingRemovedBodies.clear();
		impl->constraints.clear();
		impl->characterCollisions.Clear();
		impl->characters.clear();
		impl->constraintOrder.clear();
		impl->characterOrder.clear();
		impl->rootResults.clear();
		impl->rootResultHead = 0U;
		impl->rootResultCount = 0U;
		impl->liveRootIntervalCount = 0U;
		impl->nextRootIntervalSequence = 1U;
		impl->nextRootReservationGeneration = 1U;
		impl->nextRootResultSequence = 1U;
		impl->bodyIdToKey.clear();
		impl->bodyObjectToKey.clear();
		impl->shapes.clear();
		impl->shapeCache.clear();
		impl->staging.clear();
		impl->pendingEvents.clear();
		impl->pendingCommandTransitions.clear();
		impl->droppedEvents = 0U;
		impl->lastEventDrainTick = 0U;
		impl->extractionLeases.clear();
		impl->contactListener.Clear();
		impl->physicsSystem.reset();
		if(impl->jobAdapter != nullptr) {
			impl->jobAdapter->RequestStop();
			impl->jobAdapter->WaitForIdle();
		}
		impl->jobAdapter.reset();
		impl->temporaryAllocator.reset();
		if(impl->typesRegistered) {
			ReleaseJoltTypes();
			impl->typesRegistered = false;
		}
		// The allocator callback adapter is deliberately released last, after the
		// final provider reference and global RTTI object have been destroyed.
		impl->allocator.reset();
		impl->worldConfiguration = {};
		impl->initialized = false;
		impl->healthy.store(true, std::memory_order_release);
		return Success("Jolt backend shutdown completed in provider-safe order.");
	}

	PhysicsBackendResult JoltPhysicsBackend::CreateWorld(
		const PhysicsBackendWorldConfiguration& configuration) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem != nullptr) {
			return Rejected(PhysicsBackendErrorCode::InvalidState, "A Jolt world is already active.");
		}
		if(!configuration.world.IsValid() || !configuration.settings.Validate().accepted
			|| configuration.maximumBodies == 0U) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The backend world configuration is invalid.");
		}

		try {
			impl->broadPhaseLayers.Configure(configuration.settings);
			impl->objectPairFilter.Configure(configuration.settings);
			impl->objectVsBroadPhaseFilter.Configure(configuration.settings, impl->objectPairFilter);
			impl->characterCollisions.Configure(impl->objectPairFilter);
			impl->physicsSystem = std::make_unique<JPH::PhysicsSystem>();
			impl->physicsSystem->Init(
				configuration.maximumBodies,
				0U,
				configuration.maximumBodyPairs,
				configuration.maximumContactConstraints,
				impl->broadPhaseLayers,
				impl->objectVsBroadPhaseFilter,
				impl->objectPairFilter);
			// Project quality is provider-neutral authoring data. Apply it before any
			// body or constraint can enter this generation so diagnostics and results
			// describe one coherent solver profile for the world's whole lifetime.
			JPH::PhysicsSettings providerSettings = impl->physicsSystem->GetPhysicsSettings();
			providerSettings.mNumVelocitySteps = configuration.settings.velocityIterations;
			providerSettings.mNumPositionSteps = configuration.settings.positionIterations;
			// Avoid replacing Jolt's already-matching default record. This preserves the
			// established default-world bitwise trajectory while non-default profiles
			// still apply their explicitly authored solver quality before admission.
			const JPH::PhysicsSettings& currentSettings = impl->physicsSystem->GetPhysicsSettings();
			if(currentSettings.mNumVelocitySteps != providerSettings.mNumVelocitySteps
				|| currentSettings.mNumPositionSteps != providerSettings.mNumPositionSteps) {
				impl->physicsSystem->SetPhysicsSettings(providerSettings);
			}
			impl->physicsSystem->SetContactListener(&impl->contactListener);
			impl->physicsSystem->SetBodyActivationListener(&impl->contactListener);
			impl->contactListener.Configure(std::max<std::size_t>(
				4096U, static_cast<std::size_t>(configuration.maximumContactConstraints) * 4U));
			impl->physicsSystem->SetGravity(ToJoltVector(configuration.settings.gravity));
			impl->worldConfiguration = configuration;
			impl->forceLedgerWorld=configuration.world;impl->latestCompletedStep=impl->latestExternalAttempt=0;
			impl->bodyOrderGeneration = 1U;
			impl->lastEventDrainTick = 0U;
			impl->rootResultHead = 0U;
			impl->rootResultCount = 0U;
			impl->liveRootIntervalCount = 0U;
			impl->nextRootIntervalSequence = 1U;
			impl->nextRootReservationGeneration = 1U;
			impl->nextRootResultSequence = 1U;
			return impl->CheckProviderHealth()
				? Success("The Jolt world was created.")
				: ProviderFailure("Jolt reported a fatal failure while creating the world.", true);
		} catch(const std::exception& exception) {
			impl->physicsSystem.reset();
			impl->healthy.store(false, std::memory_order_release);
			return ProviderFailure(std::string("Jolt world creation failed: ") + exception.what(), true);
		} catch(...) {
			impl->physicsSystem.reset();
			impl->healthy.store(false, std::memory_order_release);
			return ProviderFailure("Jolt world creation failed with an unknown exception.", true);
		}
	}

	PhysicsBackendResult JoltPhysicsBackend::DestroyWorld(PhysicsWorldHandle world) {
		std::lock_guard lock(impl->mutex);
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(world, impl->worldConfiguration.world)) {
			return Rejected(PhysicsBackendErrorCode::StaleWorld, "The requested Jolt world is absent or stale.");
		}
		impl->physicsSystem->SetContactListener(nullptr);
		impl->physicsSystem->SetBodyActivationListener(nullptr);
		for(auto& [key, constraint] : impl->constraints) {
			(void)key;
			if(constraint.added) impl->physicsSystem->RemoveConstraint(constraint.constraint);
		}
		impl->characterCollisions.Clear();
		impl->characters.clear();
		impl->constraints.clear();
		for(auto& [key, body] : impl->bodies) {
			(void)key;
			if(body.added) impl->physicsSystem->GetBodyInterface().RemoveBody(body.bodyId);
			impl->physicsSystem->GetBodyInterface().DestroyBody(body.bodyId);
		}
		impl->bodies.clear();
		impl->bodyOrder.clear();
		impl->bodyOrderIndices.clear();
		impl->dirtyBodyKeys.clear();
		impl->activeBodiesScratch.clear();
		impl->activeBodiesScratch.shrink_to_fit();
		impl->pendingRemovedBodies.clear();
		impl->constraints.clear();
		impl->characters.clear();
		impl->constraintOrder.clear();
		impl->characterOrder.clear();
		impl->rootResults.clear();
		impl->rootResultHead = 0U;
		impl->rootResultCount = 0U;
		impl->liveRootIntervalCount = 0U;
		impl->bodyIdToKey.clear();
		impl->bodyObjectToKey.clear();
		impl->shapes.clear();
		impl->shapeCache.clear();
		impl->staging.clear();
		impl->pendingEvents.clear();
		impl->pendingCommandTransitions.clear();
		impl->droppedEvents = 0U;
		impl->lastEventDrainTick = 0U;
		impl->extractionLeases.clear();
		impl->contactListener.Clear();
		impl->physicsSystem.reset();
		impl->worldConfiguration = {};
		return Success("The Jolt world and all provider records were destroyed.");
	}

	PhysicsBackendResult JoltPhysicsBackend::ReplaceWorld(
		const PhysicsBackendWorldConfiguration&,
		PhysicsBackendStagingToken&) {
		return Rejected(PhysicsBackendErrorCode::Unsupported,
			"Atomic whole-world replacement is reserved for the lifecycle integration slice.");
	}

	PhysicsCookResult JoltPhysicsBackend::CookShape(const PhysicsCookRequest& request) {
		std::lock_guard lock(impl->mutex);
		PhysicsCookResult result;
		result.recipeHash = request.recipe.stableRecipeHash;
		result.formatFamily = std::string(kJoltCookFormatFamily);
		result.provider = std::string(kJoltProviderName);
		result.providerVersion = std::string(kJoltProviderVersion);
		result.providerRevision = std::string(kJoltProviderRevision);
		result.formatVersion = kJoltCookFormatVersion;
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) {
			result.result = ready;
			return result;
		}
		if(request.recipe.stableRecipeHash == 0U
			|| (request.recipe.cookedPayload != nullptr && !request.recipe.cookedPayload->empty())) {
			result.result = Rejected(PhysicsBackendErrorCode::InvalidArgument,
				"Cooking requires a nonzero normalized recipe hash and uncooked source geometry.");
			return result;
		}
		if(request.world.IsValid() && (impl->physicsSystem == nullptr
			|| !HandleMatchesWorld(request.world, impl->worldConfiguration.world))) {
			result.result = Rejected(PhysicsBackendErrorCode::StaleWorld,
				"The optional cooking world handle is stale.");
			return result;
		}
		const float maximumExtent = impl->physicsSystem != nullptr
			? impl->worldConfiguration.settings.maxShapeExtent
			: kPhysicsMaximumShapeExtent;
		if(!ValidShapeDimensions(request.recipe, maximumExtent)) {
			result.result = Rejected(PhysicsBackendErrorCode::InvalidArgument,
				"The collider recipe is invalid, degenerate, oversized, or exceeds cooking limits.");
			return result;
		}

		try {
			JPH::ShapeSettings::ShapeResult shapeResult = CreateRecipeShape(
				request.recipe, maximumExtent, 0U);
			if(!shapeResult.IsValid()) {
				result.result = ProviderFailure(shapeResult.HasError()
					? std::string(shapeResult.GetError().c_str())
					: "Jolt returned an empty cooked shape result.");
				return result;
			}

			std::ostringstream bytes(std::ios::binary | std::ios::out);
			JPH::StreamOutWrapper stream(bytes);
			JPH::Shape::ShapeToIDMap shapes;
			JPH::Shape::MaterialToIDMap materials;
			shapeResult.Get()->SaveWithChildren(stream, shapes, materials);
			if(stream.IsFailed()) {
				result.result = ProviderFailure("Jolt failed while serializing the cooked shape.");
				return result;
			}
			const std::string serialized = bytes.str();
			if(serialized.empty() || serialized.size() > kMaximumCookedPayloadBytes) {
				result.result = Rejected(PhysicsBackendErrorCode::CapacityExceeded,
					"The cooked shape payload is empty or exceeds the configured payload bound.");
				return result;
			}
			result.payload.resize(serialized.size());
			std::memcpy(result.payload.data(), serialized.data(), serialized.size());
			result.payloadChecksum = CookedPayloadChecksum(result.payload);
			result.result = Success("The collider recipe was cooked with Jolt Physics 5.6.");
		} catch(const std::exception& exception) {
			result.result = ProviderFailure(std::string("Jolt collider cooking failed: ") + exception.what());
		} catch(...) {
			result.result = ProviderFailure("Jolt collider cooking failed with an unknown exception.");
		}
		return result;
	}

	PhysicsBackendResult JoltPhysicsBackend::CreateShape(
		PhysicsWorldHandle world,
		PhysicsShapeHandle handle,
		const PhysicsShapeRecipe& recipe,
		PhysicsBackendStagingToken& staging) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(world, impl->worldConfiguration.world)
			|| !HandleMatchesWorld(handle, world)
			|| !ValidShapeDimensions(recipe, impl->worldConfiguration.settings.maxShapeExtent)) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The shape request contains a stale handle or invalid dimensions.");
		}
		const std::uint64_t key = HandleKey(handle);
		if(impl->shapes.contains(key)) {
			return Rejected(PhysicsBackendErrorCode::InvalidState, "The shape handle is already populated.");
		}
		PhysicsBackendResult stagingResult = impl->EnsureStaging(staging, world);
		if(!stagingResult.Succeeded()) return stagingResult;

		try {
			JPH::ShapeSettings::ShapeResult shapeResult;
			// Terrain keeps only the current prepared payload per owner. Do not opt
			// its changing authored generations into the legacy world-lifetime strong
			// cache: worker cooking already saved the expensive BVH, and retaining all
			// retired terrain native shapes would introduce a second lifetime leak.
			const bool cacheShape = recipe.stableRecipeHash != 0U && !recipe.terrainHeightField.has_value();
			if(cacheShape) {
				const auto cached = impl->shapeCache.find(recipe.stableRecipeHash);
				if(cached != impl->shapeCache.end()) shapeResult.Set(cached->second);
			}
			if(!shapeResult.IsValid()) {
				// The same recursive path handles source recipes and opaque cooked
				// children, so compounds may freely contain several cooked assets.
				shapeResult = CreateRecipeShape(
					recipe, impl->worldConfiguration.settings.maxShapeExtent, 0U);
			}
			if(!shapeResult.IsValid()) {
				return ProviderFailure(shapeResult.HasError()
					? std::string(shapeResult.GetError().c_str())
					: "Jolt returned an empty shape result.");
			}
			if(cacheShape) {
				impl->shapeCache.try_emplace(recipe.stableRecipeHash, shapeResult.Get());
			}
			impl->shapes.emplace(key, Impl::ShapeRecord{handle, shapeResult.Get(), staging.value});
			impl->staging.at(staging.value).shapeKeys.push_back(key);
			return Success("The Jolt shape was prepared off-world.");
		} catch(const std::exception& exception) {
			return ProviderFailure(std::string("Jolt shape creation failed: ") + exception.what());
		} catch(...) {
			return ProviderFailure("Jolt shape creation failed with an unknown exception.");
		}
	}

	PhysicsBackendResult JoltPhysicsBackend::DestroyShape(PhysicsShapeHandle handle) {
		std::lock_guard lock(impl->mutex);
		if(!HandleMatchesWorld(handle, impl->worldConfiguration.world)) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The shape handle is stale.");
		}
		return impl->shapes.erase(HandleKey(handle)) == 1U
			? Success("The engine released its Jolt shape reference.")
			: Rejected(PhysicsBackendErrorCode::StaleHandle, "The shape handle was not found.");
	}

	PhysicsBackendResult JoltPhysicsBackend::CreateBody(
		const PhysicsBodyCreateRequest& request,
		PhysicsBackendStagingToken& staging) {
		const bool insideBatchAdmission = batchAdmissionOwner == this;
		std::unique_lock<std::shared_mutex> lock(impl->mutex, std::defer_lock);
		if(!insideBatchAdmission) {
			lock.lock();
			const PhysicsBackendResult ready = impl->CheckReady();
			if(!ready.Succeeded()) return ready;
		}
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(request.handle, impl->worldConfiguration.world)
			|| !HandleMatchesWorld(request.shape, impl->worldConfiguration.world)
			|| request.objectId == TerraEngine::EMPTY_UUID
			|| request.objectGeneration == 0U || request.componentGeneration == 0U
			|| !request.pose.IsFinite() || !IsUsableRotation(request.pose.rotation)
			|| !request.linearVelocity.IsFinite()
			|| !request.angularVelocity.IsFinite() || request.collisionLayer >= kJoltObjectLayerCount
			|| !impl->worldConfiguration.settings.layers[request.collisionLayer].enabled
			|| !std::isfinite(request.mass) || request.mass <= 0.0F
			|| !std::isfinite(request.friction) || request.friction < 0.0F
			|| !std::isfinite(request.restitution) || request.restitution < 0.0F
			|| !std::isfinite(request.linearDamping) || request.linearDamping < 0.0F
			|| !std::isfinite(request.angularDamping) || request.angularDamping < 0.0F
			|| !std::isfinite(request.maximumLinearVelocity) || request.maximumLinearVelocity <= 0.0F
			|| !std::isfinite(request.maximumAngularVelocity) || request.maximumAngularVelocity <= 0.0F
			|| !std::isfinite(request.gravityFactor) || request.gravityFactor < 0.0F) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The body request is invalid or stale.");
		}
		const std::uint64_t bodyKey = HandleKey(request.handle);
		const auto shape = impl->shapes.find(HandleKey(request.shape));
		if(impl->bodies.contains(bodyKey) || shape == impl->shapes.end()) {
			return Rejected(PhysicsBackendErrorCode::InvalidState,
				"The body handle already exists or its shape is missing.");
		}
		if(request.motionType != PhysicsMotionType::Static && shape->second.shape->MustBeStatic()) {
			return Rejected(PhysicsBackendErrorCode::Unsupported,
				"This cooked shape contains triangle-mesh geometry and can only be used by a static body.");
		}
		if(!insideBatchAdmission) {
			PhysicsBackendResult stagingResult = impl->EnsureStaging(staging, impl->worldConfiguration.world);
			if(!stagingResult.Succeeded()) return stagingResult;
			// A later single-body mutation changes the packet's authored ordering. Abort
			// any earlier background preparation and let CommitStaging rebuild the one
			// canonical partition stream instead of finalizing stale shuffled ID arrays.
			impl->AbortPreparedActivationPartitions(impl->staging.at(staging.value));
		}

		try {
			const std::uint32_t allowedDegreesOfFreedom = request.allowedDegreesOfFreedom & 0x3FU;
			const bool fullyLocked = request.motionType == PhysicsMotionType::Dynamic
				&& allowedDegreesOfFreedom == 0U;
			// Jolt explicitly disallows EAllowedDOFs::None. Represent an authored
			// fully locked dynamic body as an immovable provider body while retaining
			// its engine motion intent for serialization and diagnostics.
			const PhysicsMotionType providerMotionType = fullyLocked
				? PhysicsMotionType::Static
				: request.motionType;
			JPH::BodyCreationSettings settings(
				shape->second.shape,
				ToJoltPosition(request.pose.position),
				ToJoltRotation(request.pose.rotation),
				ToJoltMotionType(providerMotionType),
				static_cast<JPH::ObjectLayer>(request.collisionLayer));
			settings.mLinearVelocity = ToJoltVector(request.linearVelocity);
			settings.mAngularVelocity = ToJoltVector(request.angularVelocity);
			settings.mMotionQuality = ToJoltMotionQuality(request.motionQuality);
			settings.mFriction = request.friction;
			settings.mRestitution = request.restitution;
			settings.mLinearDamping = request.linearDamping;
			settings.mAngularDamping = request.angularDamping;
			settings.mMaxLinearVelocity = request.maximumLinearVelocity;
			settings.mMaxAngularVelocity = request.maximumAngularVelocity;
			if(providerMotionType == PhysicsMotionType::Dynamic) {
				settings.mAllowedDOFs = static_cast<JPH::EAllowedDOFs>(allowedDegreesOfFreedom);
			}
			settings.mIsSensor = request.sensor;
			settings.mAllowSleeping = request.allowSleeping;
			settings.mGravityFactor = request.useGravity ? request.gravityFactor : 0.0F;
			settings.mUserData = EncodeCollisionMetadata(
				request.collisionLayer,
				request.collisionMask,
				request.frictionCombine,
				request.restitutionCombine);
			if(request.motionType == PhysicsMotionType::Dynamic && request.mass > 0.0F) {
				settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
				settings.mMassPropertiesOverride.mMass = request.mass;
			}
			JPH::Body* body = impl->physicsSystem->GetBodyInterface().CreateBody(settings);
			if(body == nullptr) {
				return Rejected(PhysicsBackendErrorCode::CapacityExceeded, "Jolt body capacity is exhausted.");
			}
			const JPH::BodyID providerBodyId = body->GetID();
			auto [bodyRecord, inserted] = impl->bodies.emplace(bodyKey, Impl::BodyRecord{
				request.handle, request.objectId, request.objectGeneration,
				request.componentGeneration, providerBodyId, request.mass,
				request.motionType, request.collisionLayer, request.collisionMask,
				request.frictionCombine, request.restitutionCombine,
				request.sensor, fullyLocked, request.startAwake, request.enabled, false, staging.value});
			(void)inserted;
			bodyRecord->second.retainedState.handle = request.handle;
			bodyRecord->second.retainedState.pose = request.pose;
			bodyRecord->second.retainedState.linearVelocity = request.linearVelocity;
			bodyRecord->second.retainedState.angularVelocity = request.angularVelocity;
			bodyRecord->second.retainedState.mass = request.mass;
			bodyRecord->second.retainedState.awake = request.startAwake;
			bodyRecord->second.retainedState.objectId = request.objectId;
			bodyRecord->second.retainedState.objectGeneration = request.objectGeneration;
			bodyRecord->second.retainedState.componentGeneration = request.componentGeneration;
			bodyRecord->second.retainedState.fields = PhysicsBodyStateFieldMask::BodyState;
			bodyRecord->second.retainedState.change = PhysicsBodyStateChangeMask::Created;
			bodyRecord->second.retainedState.motionType = request.motionType;
			bodyRecord->second.hasRetainedState = true;
			impl->bodyIdToKey[providerBodyId.GetIndexAndSequenceNumber()] = bodyKey;
			// Do not update the object lookup while staging. A replacement body can
			// share the authored identity with a live body; callers must keep seeing
			// that live record until the protected commit boundary swaps the index.
			impl->staging.at(staging.value).bodyKeys.push_back(bodyKey);
			return Success("The Jolt body was staged without broad-phase visibility.");
		} catch(const std::exception& exception) {
			return ProviderFailure(std::string("Jolt body creation failed: ") + exception.what());
		} catch(...) {
			return ProviderFailure("Jolt body creation failed with an unknown exception.");
		}
	}

	PhysicsBackendResult JoltPhysicsBackend::CreateBodies(
		std::span<const PhysicsBodyCreateRequest> requests,
		PhysicsBackendStagingToken& staging) {
		if(requests.empty()) return Success("The empty body packet required no provider admission work.");
		std::lock_guard lock(impl->mutex);
		if(batchAdmissionOwner != nullptr) {
			return Rejected(PhysicsBackendErrorCode::InvalidState,
				"A nested provider body-admission packet is not supported.");
		}
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		const PhysicsBackendResult stagingResult = impl->EnsureStaging(staging, impl->worldConfiguration.world);
		if(!stagingResult.Succeeded()) return stagingResult;

		struct PendingBody final {
			const PhysicsBodyCreateRequest* request = nullptr;
			JPH::BodyCreationSettings settings;
			bool fullyLocked = false;
			JPH::Body* allocatedBody = nullptr;
		};
		std::vector<PendingBody> pending;
		pending.reserve(requests.size());
		std::unordered_set<std::uint64_t> pendingKeys;
		pendingKeys.reserve(requests.size());
		try {
			// Validate and materialize immutable provider settings before scheduling any
			// allocation. Worker completion order can therefore never alter admission
			// order, error precedence, or the authoring record that owns each body.
			for(const PhysicsBodyCreateRequest& request : requests) {
				if(!HandleMatchesWorld(request.handle, impl->worldConfiguration.world)
					|| !HandleMatchesWorld(request.shape, impl->worldConfiguration.world)
					|| request.objectId == TerraEngine::EMPTY_UUID
					|| request.objectGeneration == 0U || request.componentGeneration == 0U
					|| !request.pose.IsFinite() || !IsUsableRotation(request.pose.rotation)
					|| !request.linearVelocity.IsFinite() || !request.angularVelocity.IsFinite()
					|| request.collisionLayer >= kJoltObjectLayerCount
					|| !impl->worldConfiguration.settings.layers[request.collisionLayer].enabled
					|| !std::isfinite(request.mass) || request.mass <= 0.0F
					|| !std::isfinite(request.friction) || request.friction < 0.0F
					|| !std::isfinite(request.restitution) || request.restitution < 0.0F
					|| !std::isfinite(request.linearDamping) || request.linearDamping < 0.0F
					|| !std::isfinite(request.angularDamping) || request.angularDamping < 0.0F
					|| !std::isfinite(request.maximumLinearVelocity) || request.maximumLinearVelocity <= 0.0F
					|| !std::isfinite(request.maximumAngularVelocity) || request.maximumAngularVelocity <= 0.0F
					|| !std::isfinite(request.gravityFactor) || request.gravityFactor < 0.0F) {
					return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The body packet contains an invalid or stale request.");
				}
				const std::uint64_t bodyKey = HandleKey(request.handle);
				const auto shape = impl->shapes.find(HandleKey(request.shape));
				if(impl->bodies.contains(bodyKey) || !pendingKeys.insert(bodyKey).second || shape == impl->shapes.end()) {
					return Rejected(PhysicsBackendErrorCode::InvalidState,
						"The body packet reuses a handle or references a missing shape.");
				}
				if(request.motionType != PhysicsMotionType::Static && shape->second.shape->MustBeStatic()) {
					return Rejected(PhysicsBackendErrorCode::Unsupported,
						"This cooked shape contains triangle-mesh geometry and can only be used by a static body.");
				}
				const std::uint32_t allowedDegreesOfFreedom = request.allowedDegreesOfFreedom & 0x3FU;
				const bool fullyLocked = request.motionType == PhysicsMotionType::Dynamic
					&& allowedDegreesOfFreedom == 0U;
				const PhysicsMotionType providerMotionType = fullyLocked
					? PhysicsMotionType::Static
					: request.motionType;
				JPH::BodyCreationSettings settings(
					shape->second.shape,
					ToJoltPosition(request.pose.position),
					ToJoltRotation(request.pose.rotation),
					ToJoltMotionType(providerMotionType),
					static_cast<JPH::ObjectLayer>(request.collisionLayer));
				settings.mLinearVelocity = ToJoltVector(request.linearVelocity);
				settings.mAngularVelocity = ToJoltVector(request.angularVelocity);
				settings.mMotionQuality = ToJoltMotionQuality(request.motionQuality);
				settings.mFriction = request.friction;
				settings.mRestitution = request.restitution;
				settings.mLinearDamping = request.linearDamping;
				settings.mAngularDamping = request.angularDamping;
				settings.mMaxLinearVelocity = request.maximumLinearVelocity;
				settings.mMaxAngularVelocity = request.maximumAngularVelocity;
				if(providerMotionType == PhysicsMotionType::Dynamic) {
					settings.mAllowedDOFs = static_cast<JPH::EAllowedDOFs>(allowedDegreesOfFreedom);
				}
				settings.mIsSensor = request.sensor;
				settings.mAllowSleeping = request.allowSleeping;
				settings.mGravityFactor = request.useGravity ? request.gravityFactor : 0.0F;
				settings.mUserData = EncodeCollisionMetadata(
					request.collisionLayer,
					request.collisionMask,
					request.frictionCombine,
					request.restitutionCombine);
				if(request.motionType == PhysicsMotionType::Dynamic && request.mass > 0.0F) {
					settings.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
					settings.mMassPropertiesOverride.mMass = request.mass;
				}
				pending.push_back({&request, std::move(settings), fullyLocked, nullptr});
			}
		} catch(const std::exception& exception) {
			return ProviderFailure(std::string("Jolt body packet preparation failed: ") + exception.what());
		} catch(...) {
			return ProviderFailure("Jolt body packet preparation failed with an unknown exception.");
		}

		// Jolt explicitly permits CreateBodyWithoutID followed by AssignBodyID to
		// decouple independent construction from its lock-protected ID registry.
		// The slots below are disjoint and every worker joins before the protected
		// assignment loop begins, so no task can outlive this staging transaction.
		constexpr std::size_t kAllocationRangeSize = 64U;
		const std::size_t rangeCount = (pending.size() + kAllocationRangeSize - 1U) / kAllocationRangeSize;
		const std::size_t laneCount = std::min(rangeCount, impl->sharedPool.getThreadCount());
		std::atomic<std::size_t> nextRange{0U};
		std::atomic<bool> allocationFailed{false};
		JPH::BodyInterface& bodies = impl->physicsSystem->GetBodyInterface();
		auto allocateRanges = [&]() {
			for(;;) {
				const std::size_t rangeIndex = nextRange.fetch_add(1U, std::memory_order_relaxed);
				if(rangeIndex >= rangeCount) return;
				const std::size_t begin = rangeIndex * kAllocationRangeSize;
				const std::size_t end = std::min(begin + kAllocationRangeSize, pending.size());
				for(std::size_t index = begin; index < end; ++index) {
					try {
						pending[index].allocatedBody = bodies.CreateBodyWithoutID(pending[index].settings);
						if(pending[index].allocatedBody == nullptr) allocationFailed.store(true, std::memory_order_release);
					} catch(...) {
						allocationFailed.store(true, std::memory_order_release);
					}
				}
			}
		};
		std::vector<std::future<void>> futures;
		try {
			futures.reserve(laneCount > 0U ? laneCount - 1U : 0U);
			for(std::size_t lane = 1U; lane < laneCount; ++lane) {
				auto task = impl->sharedPool.createTask(allocateRanges);
				futures.push_back(task->getFuture());
				impl->sharedPool.enqueue(std::move(task), kAllocationRangeSize);
			}
		} catch(...) {
			allocationFailed.store(true, std::memory_order_release);
		}
		allocateRanges();
		for(std::future<void>& future : futures) {
			try {
				future.get();
			} catch(...) {
				allocationFailed.store(true, std::memory_order_release);
			}
		}
		if(allocationFailed.load(std::memory_order_acquire)) {
			for(PendingBody& entry : pending) {
				if(entry.allocatedBody != nullptr) bodies.DestroyBodyWithoutID(entry.allocatedBody);
			}
			return Rejected(PhysicsBackendErrorCode::CapacityExceeded,
				"Jolt could not allocate every member of the body packet.");
		}

		struct AssignedBody final {
			std::uint64_t key = 0U;
			JPH::BodyID id;
		};
		std::vector<AssignedBody> assignedBodies;
		assignedBodies.reserve(pending.size());
		auto discardAssigned = [&]() noexcept {
			// Assigned bodies are still outside Jolt's broad phase. Remove them in
			// reverse request order and restore the staging token to its pre-packet
			// state, leaving the caller authority to roll back earlier staged records.
			for(auto assigned = assignedBodies.rbegin(); assigned != assignedBodies.rend(); ++assigned) {
				auto found = impl->bodies.find(assigned->key);
				if(found != impl->bodies.end()) {
					bodies.DestroyBody(found->second.bodyId);
					impl->bodyIdToKey.erase(found->second.bodyId.GetIndexAndSequenceNumber());
					impl->bodies.erase(found);
				} else {
					// A later map insertion can throw after AssignBodyID. Reclaim that
					// ID directly instead of leaving an unreachable provider allocation.
					JPH::Body* unassigned = bodies.UnassignBodyID(assigned->id);
					if(unassigned != nullptr) bodies.DestroyBodyWithoutID(unassigned);
				}
			}
			auto stagingRecord = impl->staging.find(staging.value);
			if(stagingRecord != impl->staging.end()) {
				stagingRecord->second.bodyKeys.erase(std::remove_if(
					stagingRecord->second.bodyKeys.begin(), stagingRecord->second.bodyKeys.end(),
					[&assignedBodies](std::uint64_t key) {
						return std::find_if(assignedBodies.begin(), assignedBodies.end(),
							[key](const AssignedBody& assigned) { return assigned.key == key; }) != assignedBodies.end();
					}), stagingRecord->second.bodyKeys.end());
			}
		};
		// Sequential ID assignment fixes the provider's observable identity order
		// before any worker starts broad-phase preparation. Preparation may shuffle
		// only its private per-partition ID array, never this engine-owned sequence.
		try {
			for(PendingBody& entry : pending) {
				if(!bodies.AssignBodyID(entry.allocatedBody)) {
					for(PendingBody& unassigned : pending) {
						if(unassigned.allocatedBody != nullptr) bodies.DestroyBodyWithoutID(unassigned.allocatedBody);
					}
					discardAssigned();
					return Rejected(PhysicsBackendErrorCode::CapacityExceeded,
						"Jolt body capacity is exhausted while assigning the body packet.");
				}
				const PhysicsBodyCreateRequest& request = *entry.request;
				const std::uint64_t bodyKey = HandleKey(request.handle);
				const JPH::BodyID providerBodyId = entry.allocatedBody->GetID();
				entry.allocatedBody = nullptr; // BodyInterface now owns the assigned body.
				assignedBodies.push_back({bodyKey, providerBodyId});
			}
		} catch(...) {
			for(PendingBody& entry : pending) {
				if(entry.allocatedBody != nullptr && entry.allocatedBody->GetID().IsInvalid()) {
					bodies.DestroyBodyWithoutID(entry.allocatedBody);
				}
			}
			discardAssigned();
			return ProviderFailure("Jolt body packet ID assignment failed and was rolled back before publication.");
		}

		auto& stagingRecord = impl->staging.at(staging.value);
		impl->AbortPreparedActivationPartitions(stagingRecord);
		if(stagingRecord.constraintKeys.empty()) {
			for(std::size_t index = 0U; index < pending.size(); ++index) {
				const PhysicsBodyCreateRequest& request = *pending[index].request;
				if(!request.enabled) continue;
				const JPH::EActivation activation = request.startAwake && request.motionType != PhysicsMotionType::Static
					? JPH::EActivation::Activate
					: JPH::EActivation::DontActivate;
				if(stagingRecord.preparedActivationPartitions.empty()
					|| stagingRecord.preparedActivationPartitions.back().activation != activation) {
					stagingRecord.preparedActivationPartitions.push_back({activation, {}, nullptr, false});
				}
				stagingRecord.preparedActivationPartitions.back().bodyIds.push_back(assignedBodies[index].id);
			}
		}

		std::atomic<std::size_t> nextPreparedPartition{0U};
		std::atomic<bool> preparationFailed{false};
		auto preparePartitions = [&]() {
			for(;;) {
				const std::size_t index = nextPreparedPartition.fetch_add(1U, std::memory_order_relaxed);
				if(index >= stagingRecord.preparedActivationPartitions.size()) return;
				auto& partition = stagingRecord.preparedActivationPartitions[index];
				try {
					partition.addState = bodies.AddBodiesPrepare(partition.bodyIds.data(),
						static_cast<int>(partition.bodyIds.size()));
					partition.prepared = true;
				} catch(...) {
					preparationFailed.store(true, std::memory_order_release);
				}
			}
		};
		std::vector<std::future<void>> preparationFutures;
		try {
			const std::size_t workerCount = impl->sharedPool.getThreadCount();
			const std::size_t laneCount = workerCount > 1U
				? std::min(stagingRecord.preparedActivationPartitions.size(), workerCount)
				: 0U;
			preparationFutures.reserve(laneCount);
			for(std::size_t lane = 0U; lane < laneCount; ++lane) {
				auto task = impl->sharedPool.createTask(preparePartitions);
				preparationFutures.push_back(task->getFuture());
				impl->sharedPool.enqueue(std::move(task), 1U);
			}
		} catch(...) {
			preparationFailed.store(true, std::memory_order_release);
		}

		bool publicationFailed = false;
		try {
			// While Jolt prepares broad-phase state on worker lanes, publish the copied
			// engine records in canonical request order. These maps remain staging-only
			// until CommitStaging finalizes every prepared provider partition.
			for(std::size_t index = 0U; index < pending.size(); ++index) {
				const PendingBody& entry = pending[index];
				const PhysicsBodyCreateRequest& request = *entry.request;
				const std::uint64_t bodyKey = assignedBodies[index].key;
				const JPH::BodyID providerBodyId = assignedBodies[index].id;
				auto [bodyRecord, inserted] = impl->bodies.emplace(bodyKey, Impl::BodyRecord{
					request.handle, request.objectId, request.objectGeneration,
					request.componentGeneration, providerBodyId, request.mass,
					request.motionType, request.collisionLayer, request.collisionMask,
					request.frictionCombine, request.restitutionCombine,
					request.sensor, entry.fullyLocked, request.startAwake, request.enabled, false, staging.value});
				if(!inserted) {
					publicationFailed = true;
					break;
				}
				bodyRecord->second.retainedState.handle = request.handle;
				bodyRecord->second.retainedState.pose = request.pose;
				bodyRecord->second.retainedState.linearVelocity = request.linearVelocity;
				bodyRecord->second.retainedState.angularVelocity = request.angularVelocity;
				bodyRecord->second.retainedState.mass = request.mass;
				bodyRecord->second.retainedState.awake = request.startAwake;
				bodyRecord->second.retainedState.objectId = request.objectId;
				bodyRecord->second.retainedState.objectGeneration = request.objectGeneration;
				bodyRecord->second.retainedState.componentGeneration = request.componentGeneration;
				bodyRecord->second.retainedState.fields = PhysicsBodyStateFieldMask::BodyState;
				bodyRecord->second.retainedState.change = PhysicsBodyStateChangeMask::Created;
				bodyRecord->second.retainedState.motionType = request.motionType;
				bodyRecord->second.hasRetainedState = true;
				impl->bodyIdToKey[providerBodyId.GetIndexAndSequenceNumber()] = bodyKey;
				stagingRecord.bodyKeys.push_back(bodyKey);
			}
		} catch(...) {
			publicationFailed = true;
		}
		for(std::future<void>& future : preparationFutures) {
			try {
				future.get();
			} catch(...) {
				preparationFailed.store(true, std::memory_order_release);
			}
		}
		if(preparationFutures.empty() && !stagingRecord.preparedActivationPartitions.empty()) {
			// A stopped or zero-worker pool cannot run a task. Keep the exact same
			// documented prepare operation correct on the protected caller lane.
			preparePartitions();
		}
		if(publicationFailed || preparationFailed.load(std::memory_order_acquire)) {
			impl->AbortPreparedActivationPartitions(stagingRecord);
			discardAssigned();
			return ProviderFailure("Jolt body packet preparation or engine publication failed before visibility.");
		}
		return Success("The complete provider body packet was allocated in worker ranges and staged in request order.");
	}

	PhysicsBackendResult JoltPhysicsBackend::UpdateBody(const PhysicsBodyUpdateRequest& request) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(request.handle, impl->worldConfiguration.world)
			|| !request.pose.IsFinite() || !IsUsableRotation(request.pose.rotation)
			|| !request.linearVelocity.IsFinite()
			|| !request.angularVelocity.IsFinite() || request.collisionLayer >= kJoltObjectLayerCount
			|| !impl->worldConfiguration.settings.layers[request.collisionLayer].enabled) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The body handle is stale.");
		}
		auto body = impl->bodies.find(HandleKey(request.handle));
		if(body == impl->bodies.end()) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The body handle was not found.");
		}
		JPH::BodyInterface& bodies = impl->physicsSystem->GetBodyInterface();
		if(request.enabled && !body->second.added) {
			bodies.AddBody(body->second.bodyId, request.wake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
			body->second.added = true;
		} else if(!request.enabled && body->second.added) {
			bodies.RemoveBody(body->second.bodyId);
			body->second.added = false;
		}
		bodies.SetPositionAndRotation(body->second.bodyId,
			ToJoltPosition(request.pose.position), ToJoltRotation(request.pose.rotation),
			request.wake ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
		bodies.SetLinearAndAngularVelocity(body->second.bodyId,
			ToJoltVector(request.linearVelocity), ToJoltVector(request.angularVelocity));
		bodies.SetObjectLayer(body->second.bodyId, static_cast<JPH::ObjectLayer>(request.collisionLayer));
		body->second.collisionLayer = request.collisionLayer;
		body->second.collisionMask = request.collisionMask;
		body->second.enabled = request.enabled;
		body->second.retainedState.pose = request.pose;
		body->second.retainedState.linearVelocity = request.linearVelocity;
		body->second.retainedState.angularVelocity = request.angularVelocity;
		body->second.retainedState.awake = request.wake || body->second.retainedState.awake;
		body->second.pendingChange |= PhysicsBodyStateChangeMask::Updated;
		if(request.wake) body->second.pendingChange |= PhysicsBodyStateChangeMask::Awakened;
		impl->dirtyBodyKeys.insert(HandleKey(request.handle));
		bodies.SetUserData(body->second.bodyId, EncodeCollisionMetadata(
			request.collisionLayer,
			request.collisionMask,
			body->second.frictionCombine,
			body->second.restitutionCombine));
		return Success("The Jolt body was updated.");
	}

	PhysicsBackendResult JoltPhysicsBackend::DestroyBody(PhysicsBodyHandle handle) {
		std::lock_guard lock(impl->mutex);
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(handle, impl->worldConfiguration.world)) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The body handle is stale.");
		}
		auto body = impl->bodies.find(HandleKey(handle));
		if(body == impl->bodies.end()) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The body handle was not found.");
		}
		for(const auto& [key, constraint] : impl->constraints) {
			(void)key;
			if(constraint.bodyA == handle || constraint.bodyB == handle) {
				return Rejected(PhysicsBackendErrorCode::InvalidState, "Destroy the body's constraints transactionally before releasing its Jolt body.");
			}
		}
		if(body->second.added) impl->physicsSystem->GetBodyInterface().RemoveBody(body->second.bodyId);
		impl->physicsSystem->GetBodyInterface().DestroyBody(body->second.bodyId);
		impl->bodyIdToKey.erase(body->second.bodyId.GetIndexAndSequenceNumber());
		if(const auto indexed = impl->bodyObjectToKey.find(body->second.objectId);
			indexed != impl->bodyObjectToKey.end() && indexed->second == HandleKey(handle)) {
			impl->bodyObjectToKey.erase(indexed);
		}
		impl->pendingRemovedBodies.push_back(handle);
		impl->dirtyBodyKeys.erase(HandleKey(handle));
		impl->pendingCommandTransitions.erase(HandleKey(handle));
		impl->bodies.erase(body);
		impl->RebuildBodyOrder();
		return Success("The Jolt body was removed and destroyed.");
	}

	PhysicsBackendResult JoltPhysicsBackend::CreateConstraint(
		const PhysicsConstraintCreateRequest& request,
		PhysicsBackendStagingToken& staging) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(request.handle, impl->worldConfiguration.world)) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The constraint handle targets a stale Jolt world.");
		}
		const std::uint64_t key = HandleKey(request.handle);
		if(impl->constraints.contains(key)) return Rejected(PhysicsBackendErrorCode::InvalidState, "The constraint handle is already populated.");
		PhysicsBackendResult staged = impl->EnsureStaging(staging, impl->worldConfiguration.world);
		if(!staged.Succeeded()) return staged;
		// Constraints require the established sequential body insertion order. A
		// packet may have prepared a broad-phase batch before its dependent records
		// arrived, so release that private Jolt preparation before staging the link.
		impl->AbortPreparedActivationPartitions(impl->staging.at(staging.value));
		JPH::Ref<JPH::Constraint> providerConstraint;
		PhysicsBackendResult built = impl->BuildConstraint(request, providerConstraint);
		if(!built.Succeeded()) return built;
		impl->constraints.emplace(key, Impl::ConstraintRecord{
			request.handle, request.ownerObjectId, request.ownerObjectGeneration, request.componentGeneration,
			request.recordId, request.recordGeneration, request.kind, request.bodyA, request.bodyB,
			request.gearConstraintA, request.gearConstraintB,
			std::move(providerConstraint), request.resetGeneration, request.enabled, false, staging.value});
		impl->staging.at(staging.value).constraintKeys.push_back(key);
		return Success("The Jolt constraint was staged without solver visibility.");
	}

	PhysicsBackendResult JoltPhysicsBackend::UpdateConstraint(const PhysicsConstraintCreateRequest& request) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(request.handle, impl->worldConfiguration.world)) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The constraint handle targets a stale Jolt world.");
		}
		Impl::ConstraintRecord* existing = impl->FindConstraint(request.handle);
		if(existing == nullptr || existing->stagingToken != 0U) return Rejected(PhysicsBackendErrorCode::StaleHandle, "The constraint is missing or not committed.");
		// A gear retains references to its hinges. Rejecting a destructive hinge update
		// keeps that dependent graph atomic; the transaction path can recreate it.
		if(existing->kind == PhysicsConstraintKind::Hinge) {
			for(const auto& [key, candidate] : impl->constraints) {
				(void)key;
				if(candidate.kind == PhysicsConstraintKind::Gear
					&& (candidate.gearConstraintA == existing->handle || candidate.gearConstraintB == existing->handle)) {
					return Rejected(PhysicsBackendErrorCode::InvalidState, "A hinge referenced by a gear must be recreated transactionally.");
				}
			}
		}
		JPH::Ref<JPH::Constraint> replacement;
		PhysicsBackendResult built = impl->BuildConstraint(request, replacement);
		if(!built.Succeeded()) return built;
		const bool wasAdded = existing->added;
		if(wasAdded) impl->physicsSystem->RemoveConstraint(existing->constraint);
		JPH::Ref<JPH::Constraint> previous = std::move(existing->constraint);
		existing->constraint = std::move(replacement);
		existing->ownerObjectId = request.ownerObjectId;
		existing->ownerObjectGeneration = request.ownerObjectGeneration;
		existing->componentGeneration = request.componentGeneration;
		existing->recordId = request.recordId;
		existing->recordGeneration = request.recordGeneration;
		existing->kind = request.kind;
		existing->bodyA = request.bodyA;
		existing->bodyB = request.bodyB;
		existing->gearConstraintA = request.gearConstraintA;
		existing->gearConstraintB = request.gearConstraintB;
		existing->resetGeneration = request.resetGeneration;
		existing->enabled = request.enabled;
		// Updates run only for committed records, so an enabled replacement must
		// immediately join Jolt's solver even when the previous record was disabled.
		existing->added = request.enabled;
		if(existing->added) impl->physicsSystem->AddConstraint(existing->constraint);
		return Success("The Jolt constraint was atomically replaced at the protected boundary.");
	}

	PhysicsBackendResult JoltPhysicsBackend::DestroyConstraint(PhysicsConstraintHandle handle) {
		std::lock_guard lock(impl->mutex);
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(handle, impl->worldConfiguration.world)) return Rejected(PhysicsBackendErrorCode::StaleHandle, "The constraint handle is stale.");
		auto found = impl->constraints.find(HandleKey(handle));
		if(found == impl->constraints.end() || found->second.handle != handle) return Rejected(PhysicsBackendErrorCode::StaleHandle, "The constraint handle was not found.");
		if(found->second.kind == PhysicsConstraintKind::Hinge) {
			for(const auto& [key, candidate] : impl->constraints) {
				(void)key;
				if(candidate.kind == PhysicsConstraintKind::Gear
					&& (candidate.gearConstraintA == found->second.handle || candidate.gearConstraintB == found->second.handle)) {
					return Rejected(PhysicsBackendErrorCode::InvalidState, "A hinge referenced by a gear must be destroyed transactionally.");
				}
			}
		}
		if(found->second.added) impl->physicsSystem->RemoveConstraint(found->second.constraint);
		impl->constraints.erase(found);
		impl->RebuildConstraintOrder();
		return Success("The Jolt constraint was removed before its provider reference was released.");
	}

	PhysicsBackendResult JoltPhysicsBackend::CreateCharacter(
		const PhysicsCharacterCreateRequest& request,
		PhysicsBackendStagingToken& staging) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(request.handle, impl->worldConfiguration.world)
			|| request.objectId == TerraEngine::EMPTY_UUID || request.objectGeneration == 0U || request.componentGeneration == 0U
			|| !request.pose.IsFinite() || !IsUsableRotation(request.pose.rotation) || !request.localCenter.IsFinite()
			|| !IsUsableAxis(request.upDirection) || !std::isfinite(request.radius) || !std::isfinite(request.height)
			|| request.radius <= 0.0F || request.height <= 0.0F || request.height < 2.0F * request.radius
			|| !std::isfinite(request.stepHeight) || request.stepHeight < 0.0F || !std::isfinite(request.contactPadding) || request.contactPadding < 0.0F
			|| !std::isfinite(request.maximumSlopeAngleRadians) || request.maximumSlopeAngleRadians <= 0.0F
			|| !std::isfinite(request.mass) || request.mass <= 0.0F || !std::isfinite(request.maximumStrength) || request.maximumStrength <= 0.0F
			|| !std::isfinite(request.penetrationRecoverySpeed) || request.penetrationRecoverySpeed < 0.0F
			|| !std::isfinite(request.groundAdhesion) || request.groundAdhesion < 0.0F
			|| !std::isfinite(request.gravityScale) || !std::isfinite(request.jumpSpeed) || request.jumpSpeed < 0.0F
			|| (request.rotationPolicy != PhysicsCharacterRotationPolicy::Free
				&& request.rotationPolicy != PhysicsCharacterRotationPolicy::AlignToUp
				&& request.rotationPolicy != PhysicsCharacterRotationPolicy::Locked)
			|| request.collisionLayer >= kJoltObjectLayerCount) return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The virtual-character request is invalid or stale.");
		const std::uint64_t key = HandleKey(request.handle);
		if(impl->characters.contains(key)) return Rejected(PhysicsBackendErrorCode::InvalidState, "The character handle is already populated.");
		if(impl->characters.size() >= impl->worldConfiguration.maximumBodies) {
			return Rejected(PhysicsBackendErrorCode::CapacityExceeded,
				"The virtual-character registry reached the active world's bounded admission capacity.");
		}
		PhysicsBackendResult staged = impl->EnsureStaging(staging, impl->worldConfiguration.world);
		if(!staged.Succeeded()) return staged;
		try {
			JPH::ShapeSettings::ShapeResult shape = request.shapeKind == PhysicsShapeKind::Capsule
				? JPH::CapsuleShapeSettings(0.5F * (request.height - 2.0F * request.radius), request.radius).Create()
				: request.shapeKind == PhysicsShapeKind::Cylinder
					? JPH::CylinderShapeSettings(0.5F * request.height, request.radius).Create()
					: JPH::ShapeSettings::ShapeResult{};
			if(!shape.IsValid()) return Rejected(PhysicsBackendErrorCode::Unsupported, "A virtual character requires a valid capsule or cylinder shape.");
			JPH::CharacterVirtualSettings settings;
			settings.mShape = shape.Get(); settings.mShapeOffset = ToJoltVector(request.localCenter); settings.mUp = ToNormalizedJoltAxis(request.upDirection);
			// CharacterVirtual models its support region as a plane, not a finite
			// cylinder. Preserve the authored radius in the provider record while the
			// height maps to Jolt's plane offset; a later finite-support provider can
			// consume the radius without changing this engine packet.
			settings.mSupportingVolume = JPH::Plane(settings.mUp, -std::max(0.0F, request.supportVolumeHeight));
			settings.mMaxSlopeAngle = request.maximumSlopeAngleRadians; settings.mCharacterPadding = request.contactPadding;
			settings.mMass = request.mass; settings.mMaxStrength = request.maximumStrength; settings.mPenetrationRecoverySpeed = request.penetrationRecoverySpeed;
			auto character = std::make_unique<JPH::CharacterVirtual>(&settings, ToJoltPosition(request.pose.position), ToJoltRotation(request.pose.rotation), impl->physicsSystem.get());
			// The Jolt world does not discover virtual characters itself. Store the
			// provider-owned registry at the world boundary so later updates can
			// sweep against other committed controllers without an authored ColliderSet.
			character->SetCharacterVsCharacterCollision(&impl->characterCollisions);
			character->SetListener(&impl->characterContactListener);
			impl->characters.emplace(key, Impl::CharacterRecord{request.handle, request.objectId, request.objectGeneration, request.componentGeneration,
				request.shapeKind, request.radius, request.height, request, std::move(character), {}, request.enabled, false, staging.value});
			impl->characters.at(key).lease.controller = {
				impl->worldConfiguration.world, request.handle, request.objectId,
				request.objectGeneration, request.componentGeneration};
			impl->staging.at(staging.value).characterKeys.push_back(key);
			return Success("The Jolt virtual character was staged without update visibility.");
		} catch(const std::exception& exception) {
			return ProviderFailure(std::string("Jolt virtual-character creation failed: ") + exception.what());
		}
	}

	PhysicsBackendResult JoltPhysicsBackend::UpdateCharacter(const PhysicsCharacterUpdateRequest& request) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(request.handle, impl->worldConfiguration.world)
			|| !request.desiredVelocity.IsFinite()
			// Move, jump, resize, and stop commands carry a zero-initialized pose
			// across the fixed ABI because they never consume it. Validate that pose
			// only for teleport, the one operation that actually applies it.
			|| (request.teleportRequested && (!request.pose.IsFinite() || !IsUsableRotation(request.pose.rotation)))) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The virtual-character update is invalid or stale.");
		}
		if((request.jumpRequested && (!std::isfinite(request.jumpSpeed) || request.jumpSpeed < 0.0F))
			|| (request.resizeRequested && (!std::isfinite(request.resizeHeight) || request.resizeHeight <= 0.0F))) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The virtual-character one-shot intent is invalid.");
		}
		auto found = impl->characters.find(HandleKey(request.handle));
		if(found == impl->characters.end() || found->second.handle != request.handle || found->second.stagingToken != 0U
			|| found->second.objectId != request.objectId || found->second.objectGeneration != request.objectGeneration || found->second.componentGeneration != request.componentGeneration) return Rejected(PhysicsBackendErrorCode::StaleHandle, "The virtual character identity is stale.");
		auto& record = found->second;
		if(request.resizeRequested && request.resizeHeight < 2.0F * record.radius) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The requested character resize is invalid.");
		}
		if(!request.enabled) {
			record.enabled = false;
			impl->CancelRootIntervalsForRecord(record, RootMotionIntervalError::Cancelled);
			if(record.lease.mode == CharacterMotionMode::RootMotion)
				record.rootMotionSealed = true;
			// Disable is a cancellation boundary: a controller that is later enabled
			// must not replay a delayed jump, resize, teleport, or stale velocity.
			record.intent = {};
			record.shapedPlanarVelocity = {};
			record.remainingApproachDistanceMetres = -1.0F;
			record.completedStepDuration = 0.0F;
			record.requestedPlanarVelocity = {};
			record.realizedDisplacement = {};
			record.requestedYawRadians = 0.0F;
			record.realizedYawRadians = 0.0F;
			record.physicalVerticalVelocity = 0.0F;
			record.character->SetLinearVelocity(JPH::Vec3::sZero());
			record.motionDiscontinuity = true;
			return Success("The disabled virtual character discarded pending motion intent.");
		}
		if(record.lease.state != CharacterMotionLeaseState::Unleased
			|| request.characterMotionSource != CharacterMotionCommandSource::Legacy
			|| request.characterMotionEpoch != record.lease.motionEpoch) {
			return Rejected(PhysicsBackendErrorCode::OwnershipConflict,
				"A direct character update conflicts with the current motion lease or epoch.");
		}
		record.enabled = true;
		record.intent.desiredVelocity = request.desiredVelocity;
		record.intent.motionEpoch = request.characterMotionEpoch;
		record.intent.source = CharacterMotionCommandSource::Legacy;
		if(request.jumpRequested) {
			record.intent.jumpRequested = true;
			record.intent.jumpSpeed = request.jumpSpeed;
		}
		if(request.resizeRequested) {
			record.intent.resizeRequested = true;
			record.intent.resizeHeight = request.resizeHeight;
			record.intent.recoverPenetration = request.recoverPenetration;
		}
		if(request.teleportRequested) {
			record.intent.teleportRequested = true;
			record.intent.pose = request.pose;
		}
		return Success("The virtual-character intent was stored for the next fixed step.");
	}

	PhysicsBackendResult JoltPhysicsBackend::PreflightCharacterMotionLeases(
		std::span<const CharacterMotionLeaseChange> changes) const {
		std::lock_guard lock(impl->mutex);
		return impl->PreflightCharacterMotionLeasesLocked(changes);
	}

	PhysicsBackendResult JoltPhysicsBackend::PublishCharacterMotionLeases(
		std::span<const CharacterMotionLeaseChange> changes) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult preflight = impl->PreflightCharacterMotionLeasesLocked(changes);
		if(!preflight.Succeeded()) return preflight;
		// Every row was checked before the first write. The provider already owns
		// these fixed records, so the commit allocates nothing and cannot partially
		// fail due to ordinary queue or receipt capacity.
		for(const CharacterMotionLeaseChange& change : changes) {
			auto& record = impl->characters.at(HandleKey(change.next.controller.character));
			impl->CancelRootIntervalsForRecord(record, RootMotionIntervalError::Cancelled);
			record.lease = change.next;
			record.intent = {};
			record.intent.motionEpoch = change.next.motionEpoch;
			record.lastLocomotionUpdateEpoch = 0U;
			record.shapedPlanarVelocity = {};
			record.remainingApproachDistanceMetres = -1.0F;
			record.completedStepDuration = 0.0F;
			record.requestedPlanarVelocity = {};
			record.realizedDisplacement = {};
			record.requestedYawRadians = 0.0F;
			record.realizedYawRadians = 0.0F;
			record.motionDiscontinuity = true;
			record.lastCommittedRootAnimator = {};
			record.lastCommittedRootEvaluationSequence = 0U;
			record.rootMotionSealed = false;
		}
		return Success("The complete character motion lease batch was published.");
	}

	PhysicsBackendResult JoltPhysicsBackend::PreflightCharacterExternalCarry(
		std::span<const CharacterExternalCarry> carries) const {
		std::shared_lock lock(impl->mutex);
		if(!impl->CheckReady().Succeeded() || impl->physicsSystem == nullptr)
			return Rejected(PhysicsBackendErrorCode::InvalidState,
				"The external carry world is not active.");
		if(carries.empty() || carries.size() > 4096U)
			return Rejected(PhysicsBackendErrorCode::CapacityExceeded,
				"An external carry batch exceeds its bounded capacity.");
		std::unordered_set<std::uint64_t> oldKeys;
		std::unordered_set<std::uint64_t> newKeys;
		oldKeys.reserve(carries.size());
		newKeys.reserve(carries.size());
		for(const CharacterExternalCarry& carry : carries) {
			const auto& old = carry.expectedExternalLease;
			const auto& next = carry.nextExternalLease;
			if(ValidateCharacterExternalCarry(carry) != CharacterMotionLeaseError::None
				|| !HandleMatchesWorld(old.controller.world, impl->worldConfiguration.world)
				|| !oldKeys.insert(HandleKey(old.controller.character)).second
				|| !newKeys.insert(HandleKey(next.controller.character)).second)
				return Rejected(PhysicsBackendErrorCode::InvalidArgument,
					"The external carry has an invalid or repeated controller identity.");
			const auto oldRecord = impl->characters.find(HandleKey(old.controller.character));
			const auto newRecord = impl->characters.find(HandleKey(next.controller.character));
			if(oldRecord == impl->characters.end() || !oldRecord->second.committed
				|| oldRecord->second.stagingToken != 0U || oldRecord->second.lease != old
				|| newRecord == impl->characters.end()
				|| newRecord->second.lease.controller != next.controller
				|| newRecord->second.lease.state != CharacterMotionLeaseState::Unleased)
				return Rejected(PhysicsBackendErrorCode::StaleHandle,
					"The external carry source or staged replacement is stale.");
		}
		return Success("The complete external carry is preflighted.");
	}

	bool JoltPhysicsBackend::CommitCharacterExternalCarry(
		std::span<const CharacterExternalCarry> carries) {
		std::lock_guard lock(impl->mutex);
		if(!impl->CheckReady().Succeeded() || impl->physicsSystem == nullptr
			|| carries.empty() || carries.size() > 4096U)
			return false;
		for(std::size_t index = 0U; index < carries.size(); ++index) {
			const auto& carry = carries[index];
			if(ValidateCharacterExternalCarry(carry) != CharacterMotionLeaseError::None
				|| !HandleMatchesWorld(carry.expectedExternalLease.controller.world,
					impl->worldConfiguration.world)) return false;
			const auto old = impl->characters.find(HandleKey(
				carry.expectedExternalLease.controller.character));
			const auto next = impl->characters.find(HandleKey(
				carry.nextExternalLease.controller.character));
			if(old == impl->characters.end() || !old->second.committed
				|| old->second.lease != carry.expectedExternalLease
				|| next == impl->characters.end() || !next->second.committed
				|| next->second.lease.controller != carry.nextExternalLease.controller
				|| next->second.lease.state != CharacterMotionLeaseState::Unleased)
				return false;
			for(std::size_t prior = 0U; prior < index; ++prior)
				if(carries[prior].expectedExternalLease.controller.character
						== carry.expectedExternalLease.controller.character
					|| carries[prior].nextExternalLease.controller.character
						== carry.nextExternalLease.controller.character)
					return false;
		}
		// Both controller sets are now checked under the provider lock. Only
		// already-allocated records change, so the entire batch is non-fallible.
		for(const CharacterExternalCarry& carry : carries) {
			auto& record = impl->characters.at(HandleKey(carry.nextExternalLease.controller.character));
			record.lease = carry.nextExternalLease;
			record.intent = {};
			record.intent.motionEpoch = carry.nextExternalLease.motionEpoch;
			record.shapedPlanarVelocity = {};
			record.physicalVerticalVelocity = 0.0F;
			record.motionDiscontinuity = true;
		}
		return true;
	}

	PhysicsBackendResult JoltPhysicsBackend::PublishCharacterMotionTarget(const CharacterMotionTarget& target) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(!target.frame.IsValid() || target.frame != impl->worldConfiguration.frame)
			return Rejected(PhysicsBackendErrorCode::UnsupportedFrame,
				"The typed character target does not use the active character physics frame.");
		if(!target.controller.character.IsValid() || !target.owner.IsValid()
			|| target.locomotionUpdateEpoch == 0U
			|| !target.planarVelocity.IsFinite() || !target.desiredFacing.IsFinite()
			|| !std::isfinite(target.approachDistanceMetres)
			|| (target.approachDistanceMetres < 0.0F && target.approachDistanceMetres != -1.0F)
			|| !std::isfinite(target.acceleration) || target.acceleration < 0.0F
			|| !std::isfinite(target.braking) || target.braking < 0.0F
			|| !std::isfinite(target.turnRate) || target.turnRate < 0.0F) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The typed character target is invalid.");
		}
		const auto found = impl->characters.find(HandleKey(target.controller.character));
		if(found == impl->characters.end() || !found->second.committed
			|| found->second.lease.controller != target.controller)
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The typed character target controller is stale.");
		auto& record = found->second;
		if(!record.enabled)
			return Rejected(PhysicsBackendErrorCode::InvalidState, "The leased character controller is disabled.");
		if(record.lease.state != CharacterMotionLeaseState::LocomotionOwned
			|| record.lease.owner != target.owner
			|| record.lease.authorityEpoch != target.authorityEpoch
			|| record.lease.motionEpoch != target.motionEpoch
			|| record.lease.mode != target.mode) {
			return Rejected(PhysicsBackendErrorCode::OwnershipConflict,
				"The typed character target does not match the current motion lease.");
		}
		if(target.mode != CharacterMotionMode::Velocity && !target.clearImmediately)
			return Rejected(PhysicsBackendErrorCode::Unsupported,
				"Root-motion intervals require their later dedicated physics ingress.");
		if(target.locomotionUpdateEpoch < record.lastLocomotionUpdateEpoch)
			return Rejected(PhysicsBackendErrorCode::OwnershipConflict,
				"An older prepared target cannot replace a newer controller update.");
		if(target.hasFacing && !target.clearImmediately) {
			constexpr float axisTolerance = 0.001F;
			const PhysicsVector3& center = record.settings.localCenter;
			const PhysicsVector3& up = record.settings.upDirection;
			const JPH::Vec3 rotatedUp = record.character->GetRotation() * JPH::Vec3::sAxisY();
			if((record.shapeKind != PhysicsShapeKind::Capsule && record.shapeKind != PhysicsShapeKind::Cylinder)
				|| record.settings.rotationPolicy == PhysicsCharacterRotationPolicy::Locked
				|| std::fabs(center.x) > axisTolerance || std::fabs(center.z) > axisTolerance
				|| std::fabs(up.x) > axisTolerance || std::fabs(up.y - 1.0F) > axisTolerance
				|| std::fabs(up.z) > axisTolerance
				|| std::fabs(rotatedUp.GetX()) > axisTolerance
				|| std::fabs(rotatedUp.GetY() - 1.0F) > axisTolerance
				|| std::fabs(rotatedUp.GetZ()) > axisTolerance) {
				return Rejected(PhysicsBackendErrorCode::Unsupported,
					"Requested facing needs an unlocked, upright, centered capsule or cylinder.");
			}
			if(std::fabs(target.desiredFacing.y) > axisTolerance
				|| target.desiredFacing.x * target.desiredFacing.x
					+ target.desiredFacing.z * target.desiredFacing.z <= 1.0e-8F)
				return Rejected(PhysicsBackendErrorCode::InvalidArgument,
					"Requested facing must contain a nonzero planar direction.");
		}
		record.lastLocomotionUpdateEpoch = target.locomotionUpdateEpoch;
		if(target.clearImmediately) {
			if(target.mode == CharacterMotionMode::RootMotion) {
				impl->CancelRootIntervalsForRecord(record, RootMotionIntervalError::Cancelled);
				record.rootMotionSealed = true;
			}
			record.intent = {};
			record.intent.motionEpoch = target.motionEpoch;
			record.intent.source = CharacterMotionCommandSource::Locomotion;
			record.shapedPlanarVelocity = {};
			record.remainingApproachDistanceMetres = 0.0F;
			return Success("The leased character target was cleared immediately.");
		}
		record.remainingApproachDistanceMetres = target.approachDistanceMetres;
		record.intent.desiredVelocity = target.planarVelocity;
		record.intent.desiredFacing = target.desiredFacing;
		record.intent.acceleration = target.acceleration;
		record.intent.braking = target.braking;
		record.intent.turnRate = target.turnRate;
		record.intent.hasFacing = target.hasFacing;
		record.intent.motionEpoch = target.motionEpoch;
		record.intent.source = CharacterMotionCommandSource::Locomotion;
		return Success("The leased character target was stored for fixed-step consumption.");
	}

	PhysicsBackendResult JoltPhysicsBackend::PreflightCharacterExternalRecovery(
		const CharacterExternalRecoveryTransition& transition) const {
		std::shared_lock lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		const CharacterExternalRecoveryIntent& intent = transition.intent;
		const PhysicsCharacterCommandTarget& controller = intent.expectedExternalLease.controller;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(controller.world, impl->worldConfiguration.world)
			|| intent.frame != impl->worldConfiguration.frame)
			return Rejected(PhysicsBackendErrorCode::StaleWorld,
				"The external recovery targets a stale world or physics frame.");
		const auto found = impl->characters.find(HandleKey(controller.character));
		if(found == impl->characters.end() || !found->second.committed
			|| found->second.stagingToken != 0U || found->second.lease.controller != controller
			|| found->second.character == nullptr)
			return Rejected(PhysicsBackendErrorCode::StaleHandle,
				"The external recovery controller lifetime is stale.");
		if(ValidateCharacterExternalRecoveryTransition(transition, found->second.lease)
			!= CharacterMotionLeaseError::None)
			return Rejected(PhysicsBackendErrorCode::OwnershipConflict,
				"The external recovery owner, pose, or lease transition is invalid.");
		const JPH::Vec3 up = ToNormalizedJoltAxis(found->second.settings.upDirection);
		const JPH::Vec3 recoveredUp = ToJoltRotation(intent.alignedControllerPose.rotation)
			* JPH::Vec3::sAxisY();
		if(recoveredUp.Dot(up) < 0.99F)
			return Rejected(PhysicsBackendErrorCode::InvalidArgument,
				"The recovered virtual controller pose is not upright.");
		return Success("The external recovery can atomically relocate and release the controller.");
	}

	bool JoltPhysicsBackend::CommitCharacterExternalRecovery(
		const CharacterExternalRecoveryTransition& transition) {
		std::lock_guard lock(impl->mutex);
		if(impl->physicsSystem == nullptr
			|| !HandleMatchesWorld(transition.intent.expectedExternalLease.controller.world,
				impl->worldConfiguration.world)
			|| transition.intent.frame != impl->worldConfiguration.frame)
			return false;
		const auto found = impl->characters.find(HandleKey(
			transition.intent.expectedExternalLease.controller.character));
		if(found == impl->characters.end() || !found->second.committed
			|| found->second.character == nullptr
			|| ValidateCharacterExternalRecoveryTransition(transition, found->second.lease)
				!= CharacterMotionLeaseError::None)
			return false;
		auto& record = found->second;
		// All finite/upright/frame checks and the immutable World root allocation
		// completed before this protected point. These Jolt setters do not stage a
		// command or allocate, and no second owner can interleave in PhysicsSystem.
		impl->CancelRootIntervalsForRecord(record, RootMotionIntervalError::Cancelled);
		record.character->SetPosition(ToJoltPosition(transition.intent.alignedControllerPose.position));
		record.character->SetRotation(ToJoltRotation(transition.intent.alignedControllerPose.rotation));
		record.character->SetLinearVelocity(JPH::Vec3::sZero());
		record.lease = transition.releasedLease;
		record.enabled = true;
		record.intent = {};
		record.intent.motionEpoch = transition.releasedLease.motionEpoch;
		record.intent.source = CharacterMotionCommandSource::Legacy;
		record.intent.teleportRequested = true;
		record.intent.pose = transition.intent.alignedControllerPose;
		record.shapedPlanarVelocity = {};
		record.physicalVerticalVelocity = 0.0F;
		record.remainingApproachDistanceMetres = -1.0F;
		record.completedStepDuration = 0.0F;
		record.requestedPlanarVelocity = {};
		record.realizedDisplacement = {};
		record.requestedYawRadians = 0.0F;
		record.realizedYawRadians = 0.0F;
		record.motionDiscontinuity = true;
		record.rootMotionSealed = false;
		record.lastCommittedRootAnimator = {};
		record.lastCommittedRootEvaluationSequence = 0U;
		return true;
	}

	std::optional<PhysicsPose> JoltPhysicsBackend::ReadCurrentCharacterPose(
		const PhysicsCharacterCommandTarget& controller) const {
		std::shared_lock lock(impl->mutex);
		if(!impl->CheckReady().Succeeded() || impl->physicsSystem == nullptr
			|| !HandleMatchesWorld(controller.world, impl->worldConfiguration.world))
			return std::nullopt;
		const auto found = impl->characters.find(HandleKey(controller.character));
		if(found == impl->characters.end() || !found->second.committed
			|| found->second.stagingToken != 0U || found->second.lease.controller != controller
			|| found->second.character == nullptr)
			return std::nullopt;
		// This read occurs under the same protected PhysicsSystem coordinator as
		// the abort preflight and commit; no script can supply a teleport pose.
		return PhysicsPose{FromJoltPosition(found->second.character->GetPosition()),
			FromJoltRotation(found->second.character->GetRotation())};
	}

	RootMotionIntervalAdmission JoltPhysicsBackend::ReserveRootMotionInterval(
		const RootMotionInterval& interval) {
		std::lock_guard lock(impl->mutex);
		const auto reject = [](RootMotionIntervalError error) {
			RootMotionIntervalAdmission result;
			result.error = error;
			return result;
		};
		if(!impl->CheckReady().Succeeded() || impl->physicsSystem == nullptr)
			return reject(RootMotionIntervalError::NotReady);
		if(!interval.lease.controller.character.IsValid()
			|| !HandleMatchesWorld(interval.lease.controller.world, impl->worldConfiguration.world)
			|| !interval.frame.IsValid() || interval.frame != impl->worldConfiguration.frame)
			return reject(RootMotionIntervalError::UnsupportedFrame);
		if(!interval.localTranslation.IsFinite() || !interval.frameTranslation.IsFinite()
			|| !std::isfinite(interval.localYawRadians) || !std::isfinite(interval.frameYawRadians)
			|| !std::isfinite(interval.durationSeconds) || interval.durationSeconds < 0.0F
			|| !std::isfinite(interval.maximumSpeed) || interval.maximumSpeed < 0.0F
			|| !std::isfinite(interval.maximumTurnRate) || interval.maximumTurnRate < 0.0F
			|| (interval.durationSeconds == 0.0F
				&& (interval.localTranslation.x != 0.0F || interval.localTranslation.y != 0.0F
					|| interval.localTranslation.z != 0.0F || interval.localYawRadians != 0.0F
					|| interval.frameTranslation.x != 0.0F || interval.frameTranslation.y != 0.0F
					|| interval.frameTranslation.z != 0.0F || interval.frameYawRadians != 0.0F))
			)
			return reject(RootMotionIntervalError::InvalidArgument);
		const RootMotionAnimatorIdentity& animator = interval.animator;
		const RootMotionLedgerIdentity& ledger = interval.ledger;
		if(animator.slotIndex == 0xffffffffU || animator.animatorGeneration == 0U
			|| animator.poseGeneration == 0U || animator.sourceGeneration == 0U
			|| animator.evaluationSequence == 0U || animator.bindingGeneration == 0U
			|| animator.publicationGeneration == 0U || animator.sourceBeginTick < 0
			|| animator.sourceEndTick < 0 || ledger.producerId == 0U
			|| ledger.producerSequence == 0U || ledger.idempotencyKey == 0U
			|| ledger.correlationId == 0U)
			return reject(RootMotionIntervalError::InvalidArgument);
		const auto found = impl->characters.find(HandleKey(interval.lease.controller.character));
		if(found == impl->characters.end() || !found->second.committed
			|| found->second.lease.controller != interval.lease.controller)
			return reject(RootMotionIntervalError::StaleTarget);
		auto& character = found->second;
		if(character.lease != interval.lease || character.lease.state != CharacterMotionLeaseState::LocomotionOwned
			|| character.lease.mode != CharacterMotionMode::RootMotion)
			return reject(RootMotionIntervalError::OwnershipConflict);
		if(character.rootMotionSealed) return reject(RootMotionIntervalError::StaleEvidence);
		if(!character.enabled) return reject(RootMotionIntervalError::StaleTarget);
		if(interval.frameYawRadians != 0.0F) {
			const PhysicsVector3& center = character.settings.localCenter;
			const PhysicsVector3& up = character.settings.upDirection;
			const JPH::Vec3 rotatedUp = character.character->GetRotation() * JPH::Vec3::sAxisY();
			constexpr float tolerance = 0.001F;
			if((character.shapeKind != PhysicsShapeKind::Capsule
					&& character.shapeKind != PhysicsShapeKind::Cylinder)
				|| character.settings.rotationPolicy == PhysicsCharacterRotationPolicy::Locked
				|| std::fabs(center.x) > tolerance || std::fabs(center.z) > tolerance
				|| std::fabs(up.x) > tolerance || std::fabs(up.y - 1.0F) > tolerance
				|| std::fabs(up.z) > tolerance || std::fabs(rotatedUp.GetX()) > tolerance
				|| std::fabs(rotatedUp.GetY() - 1.0F) > tolerance
				|| std::fabs(rotatedUp.GetZ()) > tolerance)
				return reject(RootMotionIntervalError::UnsupportedController);
		}
		std::size_t occupied = 0U;
		double remainingDuration = interval.durationSeconds;
		std::uint64_t latestPendingSequence = character.lastCommittedRootEvaluationSequence;
		for(const auto& slot : character.rootIntervals) {
			if(!slot) continue;
			++occupied;
			remainingDuration += slot->remainingDurationSeconds;
			if(slot->interval.animator.slotIndex != animator.slotIndex
				|| slot->interval.animator.animatorGeneration != animator.animatorGeneration
				|| slot->interval.animator.sourceGeneration != animator.sourceGeneration
				|| slot->interval.animator.bindingGeneration != animator.bindingGeneration)
				return reject(RootMotionIntervalError::StaleEvidence);
			if(slot->interval.animator.evaluationSequence == animator.evaluationSequence
				|| slot->interval.ledger == ledger)
				return reject(RootMotionIntervalError::Duplicate);
			latestPendingSequence = std::max(latestPendingSequence,
				slot->interval.animator.evaluationSequence);
		}
		if(character.lastCommittedRootEvaluationSequence != 0U
			&& (character.lastCommittedRootAnimator.slotIndex != animator.slotIndex
				|| character.lastCommittedRootAnimator.animatorGeneration != animator.animatorGeneration
				|| character.lastCommittedRootAnimator.sourceGeneration != animator.sourceGeneration
				|| character.lastCommittedRootAnimator.bindingGeneration != animator.bindingGeneration)) {
			if(occupied != 0U) return reject(RootMotionIntervalError::StaleEvidence);
			latestPendingSequence = 0U;
		}
		if(animator.evaluationSequence <= latestPendingSequence)
			return reject(RootMotionIntervalError::OutOfOrder);
		if(occupied >= character.rootIntervals.size()
			|| impl->liveRootIntervalCount >= Impl::kMaximumRootIntervals
			|| remainingDuration > 0.25 + 1.0e-6
			|| impl->nextRootIntervalSequence == 0U
			|| impl->nextRootReservationGeneration == 0U
			|| !impl->EnsureRootResultStorage()
			|| impl->rootResultCount + impl->liveRootIntervalCount + 1U
				> Impl::kMaximumRootResultRecords)
			return reject(RootMotionIntervalError::CapacityExceeded);
		auto vacant = std::find_if(character.rootIntervals.begin(), character.rootIntervals.end(),
			[](const auto& slot) { return !slot.has_value(); });
		RootMotionIntervalAdmission admitted;
		admitted.accepted = true;
		admitted.error = RootMotionIntervalError::None;
		admitted.reservation.intervalId = {impl->worldConfiguration.world,
			impl->nextRootIntervalSequence++};
		admitted.reservation.tokenGeneration = impl->nextRootReservationGeneration++;
		Impl::CharacterRecord::RootIntervalRecord record;
		record.reservation = admitted.reservation;
		record.interval = interval;
		record.remainingTranslation = interval.frameTranslation;
		record.remainingYawRadians = interval.frameYawRadians;
		record.remainingDurationSeconds = interval.durationSeconds;
		*vacant = std::move(record);
		++impl->liveRootIntervalCount;
		return admitted;
	}

	RootMotionIntervalAdmission JoltPhysicsBackend::CommitRootMotionInterval(
		RootMotionIntervalReservation reservation) {
		std::lock_guard lock(impl->mutex);
		RootMotionIntervalAdmission result;
		result.reservation = reservation;
		if(!reservation.IsValid() || reservation.intervalId.world != impl->worldConfiguration.world)
			{ result.error = RootMotionIntervalError::StaleTarget; return result; }
		for(auto& [key, character] : impl->characters) {
			(void)key;
			for(auto& slot : character.rootIntervals) {
				if(!slot || slot->reservation != reservation) continue;
				if(slot->committed) { result.error = RootMotionIntervalError::Duplicate; return result; }
				for(const auto& earlier : character.rootIntervals) {
					if(earlier && !earlier->committed
						&& earlier->reservation.intervalId.sequence < reservation.intervalId.sequence) {
						// A later ledger winner cannot overtake a still-reserved earlier
						// evaluation, even if a worker delivers its commit first.
						result.error = RootMotionIntervalError::OutOfOrder;
						return result;
					}
				}
				if(character.lease != slot->interval.lease || !character.enabled) {
					result.error = RootMotionIntervalError::OwnershipConflict;
					return result;
				}
				slot->committed = true;
				character.lastCommittedRootAnimator = slot->interval.animator;
				character.lastCommittedRootEvaluationSequence =
					slot->interval.animator.evaluationSequence;
				if(slot->remainingDurationSeconds == 0.0F) {
					// A zero-duration, zero-motion interval is complete at commit and
					// never waits for a physics tick that may not occur while paused.
					RootMotionTerminalResult terminal;
					terminal.intervalId = reservation.intervalId;
					terminal.animator = slot->interval.animator;
					terminal.ledger = slot->interval.ledger;
					terminal.disposition = RootMotionTerminalDisposition::Consumed;
					terminal.reason = RootMotionIntervalError::None;
					(void)impl->AppendRootResult({0U, terminal});
					slot.reset();
					--impl->liveRootIntervalCount;
				}
				result.accepted = true;
				result.error = RootMotionIntervalError::None;
				return result;
			}
		}
		result.error = RootMotionIntervalError::StaleTarget;
		return result;
	}

	bool JoltPhysicsBackend::CancelRootMotionIntervalReservation(
		RootMotionIntervalReservation reservation) {
		std::lock_guard lock(impl->mutex);
		if(!reservation.IsValid() || reservation.intervalId.world != impl->worldConfiguration.world)
			return false;
		for(auto& [key, character] : impl->characters) {
			(void)key;
			for(auto& slot : character.rootIntervals) {
				if(!slot || slot->reservation != reservation || slot->committed) continue;
				slot.reset();
				--impl->liveRootIntervalCount;
				return true;
			}
		}
		return false;
	}

	bool JoltPhysicsBackend::CancelRootMotionInterval(
		RootMotionIntervalId intervalId, RootMotionIntervalError reason) {
		std::lock_guard lock(impl->mutex);
		if(!intervalId.IsValid() || intervalId.world != impl->worldConfiguration.world) return false;
		for(auto& [key, character] : impl->characters) {
			(void)key;
			for(auto& slot : character.rootIntervals) {
				if(!slot || slot->reservation.intervalId != intervalId) continue;
				if(slot->committed) {
					RootMotionTerminalResult terminal;
					terminal.intervalId = intervalId;
					terminal.animator = slot->interval.animator;
					terminal.ledger = slot->interval.ledger;
					terminal.disposition = RootMotionTerminalDisposition::Cancelled;
					terminal.reason = reason;
					terminal.firstTickResultSequence = slot->firstTickResultSequence;
					terminal.lastTickResultSequence = slot->lastTickResultSequence;
					terminal.sharedTickAttribution = slot->sharedTickAttribution;
					(void)impl->AppendRootResult({0U, terminal});
				}
				slot.reset();
				--impl->liveRootIntervalCount;
				return true;
			}
		}
		return false;
	}

	void JoltPhysicsBackend::CancelRootMotionIntervals(
		const PhysicsCharacterCommandTarget& controller, RootMotionIntervalError reason) {
		std::lock_guard lock(impl->mutex);
		const auto found = impl->characters.find(HandleKey(controller.character));
		if(found == impl->characters.end() || found->second.lease.controller != controller) return;
		impl->CancelRootIntervalsForRecord(found->second, reason);
	}

	std::shared_ptr<const RootMotionResultPacket> JoltPhysicsBackend::ReadRootMotionResults(
		std::uint64_t afterCursor, std::size_t maxRecords) const {
		std::shared_lock lock(impl->mutex);
		auto packet = std::make_shared<RootMotionResultPacket>();
		packet->world = impl->worldConfiguration.world;
		packet->requestedAfterCursor = afterCursor;
		if(maxRecords > 256U) maxRecords = 256U;
		const std::uint64_t oldest = impl->rootResultCount == 0U
			? impl->nextRootResultSequence
			: impl->rootResults[impl->rootResultHead].sequence;
		packet->expiredCursor = afterCursor != 0U && afterCursor < oldest - 1U;
		packet->nextCursor = afterCursor;
		if(impl->rootResults.empty() || maxRecords == 0U) return packet;
		packet->records.reserve(std::min(maxRecords, impl->rootResultCount));
		for(std::size_t index = 0U; index < impl->rootResultCount; ++index) {
			const RootMotionResultRecord& record = impl->rootResults[
				(impl->rootResultHead + index) % impl->rootResults.size()];
			if(record.sequence <= afterCursor) continue;
			if(packet->records.size() >= maxRecords) { packet->hasMore = true; break; }
			packet->records.push_back(record);
			packet->nextCursor = record.sequence;
		}
		return packet;
	}

	bool JoltPhysicsBackend::AcknowledgeRootMotionResults(std::uint64_t throughCursor) {
		std::lock_guard lock(impl->mutex);
		if(throughCursor >= impl->nextRootResultSequence) return false;
		while(impl->rootResultCount != 0U
			&& impl->rootResults[impl->rootResultHead].sequence <= throughCursor) {
			impl->rootResultHead = (impl->rootResultHead + 1U) % impl->rootResults.size();
			--impl->rootResultCount;
		}
		return true;
	}

	bool JoltPhysicsBackend::PrepareRootMotionStepResults(
		PhysicsWorldHandle world, std::size_t plannedStepCount) {
		std::lock_guard lock(impl->mutex);
		if(!HandleMatchesWorld(world, impl->worldConfiguration.world)) return false;
		std::size_t activeControllers = 0U;
		for(const auto& [key, character] : impl->characters) {
			(void)key;
			if(std::any_of(character.rootIntervals.begin(), character.rootIntervals.end(),
				[](const auto& slot) { return slot && slot->committed; }))
				++activeControllers;
		}
		const std::size_t available = Impl::kMaximumRootResultRecords
			- impl->rootResultCount - impl->liveRootIntervalCount;
		impl->rootStepCapacityAvailable = plannedStepCount == 0U || activeControllers == 0U
			|| (activeControllers <= available / plannedStepCount);
		return impl->rootStepCapacityAvailable;
	}

	PhysicsBackendResult JoltPhysicsBackend::AdvanceCharacters(
		PhysicsWorldHandle world, PhysicsTick tick, float fixedDeltaTime) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(world, impl->worldConfiguration.world)
			|| tick == 0U || !std::isfinite(fixedDeltaTime) || fixedDeltaTime <= 0.0F) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The character fixed-step request is invalid or stale.");
		}
		for(const std::uint64_t key : impl->characterOrder) {
			auto found = impl->characters.find(key);
			if(found == impl->characters.end()) continue;
			auto& record = found->second;
			if(!record.committed || record.character == nullptr) continue;
			if(!record.enabled) {
				record.completedStepDuration = 0.0F;
				record.requestedPlanarVelocity = {};
				record.realizedDisplacement = {};
				record.requestedYawRadians = 0.0F;
				record.realizedYawRadians = 0.0F;
				record.motionDiscontinuity = true;
				continue;
			}
			auto& intent = record.intent;
			const bool currentLegacy = record.lease.state == CharacterMotionLeaseState::Unleased
				&& intent.source == CharacterMotionCommandSource::Legacy;
			const bool currentLocomotion = record.lease.state == CharacterMotionLeaseState::LocomotionOwned
				&& intent.source == CharacterMotionCommandSource::Locomotion;
			if(intent.motionEpoch != record.lease.motionEpoch || (!currentLegacy && !currentLocomotion)) {
				// This is the last gate before physical consumption. A delayed command,
				// old owner, or external suspension contributes zero even if it passed
				// an earlier queue or provider boundary.
				intent = {};
				intent.motionEpoch = record.lease.motionEpoch;
				intent.source = record.lease.state == CharacterMotionLeaseState::LocomotionOwned
					? CharacterMotionCommandSource::Locomotion : CharacterMotionCommandSource::Legacy;
				record.shapedPlanarVelocity = {};
			}
			if(!intent.desiredVelocity.IsFinite()) {
				return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The stored desired character velocity is invalid.");
			}
			// Snapshot and consume one-shot commands before calling Jolt. A later
			// provider failure must never replay an already-applied teleport or jump
			// on the next fixed step, while desired velocity intentionally persists.
			const Impl::CharacterRecord::PendingIntent pending = intent;
			intent.jumpRequested = false;
			intent.resizeRequested = false;
			intent.teleportRequested = false;
			RootMotionTickResult rootTick;
			rootTick.controller = record.lease.controller;
			rootTick.tick = tick;
			rootTick.completedStepDuration = fixedDeltaTime;
			std::array<Impl::CharacterRecord::RootIntervalRecord*, 8U> orderedRoots{};
			std::array<Impl::CharacterRecord::RootIntervalRecord*, 8U> contributingRoots{};
			std::size_t orderedRootCount = 0U;
			std::size_t contributingRootCount = 0U;
			JPH::Vec3 rootTranslation = JPH::Vec3::sZero();
			float rootYawRadians = 0.0F;
			float rootMaximumSpeed = std::numeric_limits<float>::max();
			float rootMaximumTurnRate = std::numeric_limits<float>::max();
			if(record.lease.mode == CharacterMotionMode::RootMotion
				&& record.lease.state == CharacterMotionLeaseState::LocomotionOwned
				&& impl->rootStepCapacityAvailable && !pending.teleportRequested
				&& impl->rootResultCount + impl->liveRootIntervalCount
					< Impl::kMaximumRootResultRecords) {
				for(auto& slot : record.rootIntervals)
					if(slot) orderedRoots[orderedRootCount++] = &*slot;
				std::sort(orderedRoots.begin(), orderedRoots.begin() + orderedRootCount,
					[](const auto* left, const auto* right) {
						return left->reservation.intervalId.sequence < right->reservation.intervalId.sequence;
					});
				float remainingTickSeconds = fixedDeltaTime;
				for(std::size_t index = 0U; index < orderedRootCount
					&& remainingTickSeconds > 0.0F; ++index) {
					auto& interval = *orderedRoots[index];
					// A reserved but uncommitted earlier evaluation is an ordering
					// barrier. Later samples cannot overtake its ledger decision.
					if(!interval.committed) break;
					if(interval.remainingDurationSeconds <= 0.0F) continue;
					const float overlap = std::min(remainingTickSeconds,
						interval.remainingDurationSeconds);
					const float fraction = overlap / interval.remainingDurationSeconds;
					const JPH::Vec3 fragment = ToJoltVector(interval.remainingTranslation) * fraction;
					const float yawFragment = interval.remainingYawRadians * fraction;
					rootTranslation += fragment;
					rootYawRadians += yawFragment;
					interval.remainingTranslation = FromJoltVector(
						ToJoltVector(interval.remainingTranslation) - fragment);
					interval.remainingYawRadians -= yawFragment;
					interval.remainingDurationSeconds = std::max(0.0F,
						interval.remainingDurationSeconds - overlap);
					remainingTickSeconds -= overlap;
					rootMaximumSpeed = std::min(rootMaximumSpeed, interval.interval.maximumSpeed);
					rootMaximumTurnRate = std::min(rootMaximumTurnRate,
						interval.interval.maximumTurnRate);
					rootTick.contributingIntervals[contributingRootCount] =
						interval.reservation.intervalId;
					contributingRoots[contributingRootCount++] = &interval;
				}
			}
			if(contributingRootCount != 0U) {
				// Limits bound the aggregate, not each short fragment. Uncovered
				// time stays at zero while the full fixed tick remains the divisor.
				const float maxDistance = rootMaximumSpeed * fixedDeltaTime;
				if(rootTranslation.Length() > maxDistance) {
					rootTranslation *= maxDistance / rootTranslation.Length();
					rootTick.adjustedByLimit = true;
				}
				const float maxYaw = rootMaximumTurnRate * fixedDeltaTime;
				if(std::fabs(rootYawRadians) > maxYaw) {
					rootYawRadians = std::copysign(maxYaw, rootYawRadians);
					rootTick.adjustedByLimit = true;
				}
				rootTick.contributingCount = static_cast<std::uint8_t>(contributingRootCount);
				rootTick.requestedTranslation = FromJoltVector(rootTranslation);
				rootTick.requestedYawRadians = rootYawRadians;
			}
			const JPH::RVec3 positionBeforeStep = record.character->GetPosition();
			// Jolt documents character-vs-character callbacks as non-thread-safe. This
			// provider boundary is therefore serialized under the backend mutex; Jolt's
			// rigid-body solver still uses the engine-owned ThreadPool job adapter.
			JPH::DefaultBroadPhaseLayerFilter broadPhase(impl->objectVsBroadPhaseFilter, static_cast<JPH::ObjectLayer>(record.settings.collisionLayer));
			class CharacterObjectLayerFilter final : public JPH::ObjectLayerFilter {
			public:
				CharacterObjectLayerFilter(const TerraObjectLayerPairFilter& pairs, JPH::ObjectLayer source, std::uint32_t mask)
					: pairs(pairs), source(source), mask(mask) { }
				bool ShouldCollide(JPH::ObjectLayer candidate) const override {
					return candidate < 32U && (mask & (1U << candidate)) != 0U && pairs.ShouldCollide(source, candidate);
				}
			private:
				const TerraObjectLayerPairFilter& pairs;
				JPH::ObjectLayer source;
				std::uint32_t mask;
			} objectLayer(impl->objectPairFilter, static_cast<JPH::ObjectLayer>(record.settings.collisionLayer), record.settings.collisionMask);
			JPH::BodyFilter bodyFilter;
			JPH::ShapeFilter shapeFilter;
			if(pending.teleportRequested) {
				impl->CancelRootIntervalsForRecord(record, RootMotionIntervalError::Cancelled);
				record.physicalVerticalVelocity = 0.0F;
				record.character->SetPosition(ToJoltPosition(pending.pose.position)); record.character->SetRotation(ToJoltRotation(pending.pose.rotation));
				record.character->RefreshContacts(broadPhase, objectLayer, bodyFilter, shapeFilter, *impl->temporaryAllocator);
			}
			if(pending.resizeRequested) {
				JPH::ShapeSettings::ShapeResult shape = record.shapeKind == PhysicsShapeKind::Capsule
					? JPH::CapsuleShapeSettings(0.5F * (pending.resizeHeight - 2.0F * record.radius), record.radius).Create()
					: JPH::CylinderShapeSettings(0.5F * pending.resizeHeight, record.radius).Create();
				if(!shape.IsValid() || !record.character->SetShape(shape.Get(), pending.recoverPenetration ? FLT_MAX : 0.0F, broadPhase, objectLayer, bodyFilter, shapeFilter, *impl->temporaryAllocator)) {
					// Keep the old shape and consume this one-shot refusal once. Normal
					// actor/root motion and the remaining actors still complete the tick.
					record.latestResize = CharacterResizeObservation{record.handle, tick, pending.resizeHeight, record.height, false};
				} else {
					record.height = pending.resizeHeight;
					record.latestResize = CharacterResizeObservation{record.handle, tick, pending.resizeHeight, record.height, true};
				}
			}
			const JPH::Vec3 up = ToNormalizedJoltAxis(record.settings.upDirection);
			JPH::Vec3 velocity = ToJoltVector(pending.desiredVelocity);
			record.requestedYawRadians = 0.0F;
			record.realizedYawRadians = 0.0F;
			if(record.lease.state == CharacterMotionLeaseState::LocomotionOwned
				&& record.lease.mode == CharacterMotionMode::RootMotion) {
				// Root intervals are one-shot displacement, never persistent intent.
				// The entire tick duration is the divisor even for short fragments.
				velocity = rootTranslation / fixedDeltaTime;
			} else if(record.lease.state == CharacterMotionLeaseState::LocomotionOwned
				&& record.lease.mode == CharacterMotionMode::Velocity
				&& pending.source == CharacterMotionCommandSource::Locomotion) {
				// Shape only the locomotion-owned planar contribution. Gravity,
				// platform motion, jump and solver contacts remain physical inputs.
				velocity -= up * velocity.Dot(up);
				const JPH::Vec3 shaped = ShapeLocomotionVelocity(
					ToJoltVector(record.shapedPlanarVelocity), velocity,
					pending.acceleration, pending.braking, fixedDeltaTime);
				record.shapedPlanarVelocity = FromJoltVector(shaped);
				velocity = shaped;
				if(record.remainingApproachDistanceMetres >= 0.0F) {
					// The route owner supplies remaining distance, but Physics clips
					// each actual step even when several steps have no new target.
					const float requestedDistance = velocity.Length() * fixedDeltaTime;
					if(requestedDistance > record.remainingApproachDistanceMetres
						&& requestedDistance > 0.0F)
						velocity *= record.remainingApproachDistanceMetres / requestedDistance;
					record.shapedPlanarVelocity = FromJoltVector(velocity);
				}
			} else {
				record.shapedPlanarVelocity = {};
			}
			// Root translation is a full three-dimensional animation delta. The
			// copied observation retains that full-tick request for locomotion math.
			record.requestedPlanarVelocity = record.lease.mode == CharacterMotionMode::RootMotion
				? FromJoltVector(rootTranslation / fixedDeltaTime)
				: FromJoltVector(velocity - up * velocity.Dot(up));
			if(record.settings.useGravity) {
				// Desired controller velocity is planar. While unsupported, carry the
				// prior vertical velocity so gravity and a one-shot jump evolve once per
				// fixed step instead of being erased by render-rate Move commands.
				if(record.lease.mode != CharacterMotionMode::RootMotion)
					velocity -= up * velocity.Dot(up);
				if(!record.character->IsSupported()) {
					const float priorPhysicalVertical = record.lease.mode == CharacterMotionMode::RootMotion
						? record.physicalVerticalVelocity
						: record.character->GetLinearVelocity().Dot(up);
					velocity += up * priorPhysicalVertical;
				}
				velocity += ToJoltVector(impl->worldConfiguration.settings.gravity) * record.settings.gravityScale * fixedDeltaTime;
			}
			const auto& activeContacts = record.character->GetActiveContacts();
			const bool touchesAnotherCharacter = std::any_of(activeContacts.begin(), activeContacts.end(),
				[](const JPH::CharacterContact& contact) {
					return contact.mHadCollision && !contact.mCharacterIDB.IsInvalid();
				});
			if(record.character->IsSupported() && !record.character->GetGroundBodyID().IsInvalid()
				&& !touchesAnotherCharacter) {
				// Jolt averages support velocities across contacts. A real ground BodyID
				// alone is insufficient when a controller contact is also present, so
				// conservatively retain platform velocity only without any character hit.
				velocity += record.character->GetGroundVelocity();
			}
			if(pending.jumpRequested) {
				velocity -= up * velocity.Dot(up);
				velocity += up * (pending.jumpSpeed > 0.0F ? pending.jumpSpeed : record.settings.jumpSpeed);
			}
			if(rootYawRadians != 0.0F && !pending.teleportRequested) {
				// The yaw interval rotates the symmetric virtual controller exactly
				// once; it does not become persistent angular velocity.
				record.character->SetRotation((JPH::Quat::sRotation(up, rootYawRadians)
					* record.character->GetRotation()).Normalized());
				record.requestedYawRadians = rootYawRadians;
				record.realizedYawRadians = rootYawRadians;
			} else if(pending.hasFacing && pending.turnRate > 0.0F
				&& record.lease.state == CharacterMotionLeaseState::LocomotionOwned
				&& record.lease.mode == CharacterMotionMode::Velocity
				&& !pending.teleportRequested) {
				// Only a validated upright symmetric controller reaches this path.
				// Yaw before ExtendedUpdate changes facing without teleporting the
				// scene Transform or changing the collision volume.
				const JPH::Quat currentRotation = record.character->GetRotation();
				JPH::Vec3 forward = currentRotation * JPH::Vec3::sAxisZ();
				forward -= up * forward.Dot(up);
				const JPH::Vec3 desired = ToJoltVector(pending.desiredFacing).Normalized();
				if(forward.LengthSq() > 1.0e-8F) {
					forward = forward.Normalized();
					const float remainingYaw = std::atan2(up.Dot(forward.Cross(desired)),
						forward.Dot(desired));
					const float stepYaw = std::clamp(remainingYaw,
						-pending.turnRate * fixedDeltaTime, pending.turnRate * fixedDeltaTime);
					record.requestedYawRadians = stepYaw;
					record.realizedYawRadians = stepYaw;
					if(stepYaw != 0.0F) {
						// Repeated small turns accumulate floating-point norm error.
						// Keep the provider orientation unit length before extraction.
						record.character->SetRotation((JPH::Quat::sRotation(up, stepYaw)
							* currentRotation).Normalized());
					}
				}
			}
			record.character->SetLinearVelocity(velocity);
			JPH::CharacterVirtual::ExtendedUpdateSettings settings;
			settings.mStickToFloorStepDown = -up * record.settings.groundAdhesion;
			settings.mWalkStairsStepUp = record.settings.allowStairWalking ? up * record.settings.stepHeight : JPH::Vec3::sZero();
			record.character->ExtendedUpdate(fixedDeltaTime, ToJoltVector(impl->worldConfiguration.settings.gravity) * record.settings.gravityScale,
				settings, broadPhase, objectLayer, bodyFilter, shapeFilter, *impl->temporaryAllocator);
			if(pending.teleportRequested || record.character->IsSupported()) {
				record.physicalVerticalVelocity = 0.0F;
			} else if(record.lease.mode == CharacterMotionMode::RootMotion) {
				// A ceiling may cancel the requested root Y inside Jolt. Never
				// subtract requested root from Jolt's already-clamped result;
				// retain only the independently authored physical component.
				record.physicalVerticalVelocity = velocity.Dot(up)
					- rootTranslation.Dot(up) / fixedDeltaTime;
			} else {
				record.physicalVerticalVelocity = record.character->GetLinearVelocity().Dot(up);
			}
			record.completedStepDuration = fixedDeltaTime;
			record.motionDiscontinuity = pending.teleportRequested;
			record.realizedDisplacement = pending.teleportRequested ? PhysicsVector3{}
				: FromJoltPosition(record.character->GetPosition() - positionBeforeStep);
			if(contributingRootCount != 0U) {
				// Jolt resolves the aggregate against contacts once. Each source
				// interval references this same complete-tick observation, never a
				// fabricated independent fragment collision result.
				rootTick.realizedTranslation = record.realizedDisplacement;
				rootTick.realizedYawRadians = record.realizedYawRadians;
				const JPH::Vec3 residual = ToJoltVector(record.realizedDisplacement)
					- velocity * fixedDeltaTime;
				rootTick.adjustedByCollision = residual.LengthSq() > 1.0e-6F;
				const std::uint64_t tickSequence = impl->AppendRootResult({0U, rootTick});
				for(std::size_t index = 0U; index < contributingRootCount; ++index) {
					auto& interval = *contributingRoots[index];
					if(interval.firstTickResultSequence == 0U)
						interval.firstTickResultSequence = tickSequence;
					interval.lastTickResultSequence = tickSequence;
					interval.adjustedByLimit |= rootTick.adjustedByLimit;
					interval.adjustedByCollision |= rootTick.adjustedByCollision;
					interval.sharedTickAttribution |= contributingRootCount > 1U;
					if(interval.remainingDurationSeconds > 0.0F) continue;
					RootMotionTerminalResult terminal;
					terminal.intervalId = interval.reservation.intervalId;
					terminal.animator = interval.interval.animator;
					terminal.ledger = interval.interval.ledger;
					terminal.disposition = interval.adjustedByLimit || interval.adjustedByCollision
						? RootMotionTerminalDisposition::Adjusted
						: RootMotionTerminalDisposition::Consumed;
					terminal.reason = RootMotionIntervalError::None;
					terminal.finalTick = tick;
					terminal.firstTickResultSequence = interval.firstTickResultSequence;
					terminal.lastTickResultSequence = interval.lastTickResultSequence;
					terminal.sharedTickAttribution = interval.sharedTickAttribution;
					(void)impl->AppendRootResult({0U, terminal});
					for(auto& slot : record.rootIntervals) {
						if(slot && &*slot == &interval) {
							slot.reset();
							--impl->liveRootIntervalCount;
							break;
						}
					}
				}
			}
			if(record.remainingApproachDistanceMetres >= 0.0F && !pending.teleportRequested) {
				JPH::Vec3 realizedPlanar = ToJoltVector(record.realizedDisplacement);
				realizedPlanar -= up * realizedPlanar.Dot(up);
				record.remainingApproachDistanceMetres = std::max(0.0F,
					record.remainingApproachDistanceMetres - realizedPlanar.Length());
			}
			// Desired velocity persists until another Move/stop command arrives. The
			// snapshot above already consumed the one-shot operations for this tick.
		}
		return Success("The serialized Jolt virtual-character update completed.");
	}

	PhysicsBackendResult JoltPhysicsBackend::DestroyCharacter(PhysicsCharacterHandle handle) {
		std::lock_guard lock(impl->mutex);
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(handle, impl->worldConfiguration.world)) return Rejected(PhysicsBackendErrorCode::StaleHandle, "The character handle is stale.");
		auto found = impl->characters.find(HandleKey(handle));
		if(found == impl->characters.end() || found->second.handle != handle) return Rejected(PhysicsBackendErrorCode::StaleHandle, "The character handle was not found.");
		// Retirement resolves any committed animation ledger interval before the
		// provider-owned character storage disappears from this world.
		impl->CancelRootIntervalsForRecord(found->second, RootMotionIntervalError::Cancelled);
		impl->characterCollisions.Remove(found->second.character.get());
		impl->characters.erase(found);
		impl->RebuildCharacterOrder();
		return Success("The virtual character was destroyed before provider-world teardown.");
	}

	PhysicsBackendResult JoltPhysicsBackend::ApplyCommand(const PhysicsCommand& command) {
		std::unique_lock lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || command.worldId != impl->worldConfiguration.world.worldId
			|| command.worldGeneration != impl->worldConfiguration.world.worldGeneration) {
			return Rejected(PhysicsBackendErrorCode::StaleWorld, "The command targets a stale Jolt world.");
		}
		if(command.type == PhysicsCommandType::ResetConstraint) {
			const PhysicsConstraintResetPayload* reset = std::get_if<PhysicsConstraintResetPayload>(&command.payload);
			Impl::ConstraintRecord* constraint = impl->FindConstraint(command.constraint);
			if(reset == nullptr || constraint == nullptr || command.recordId != constraint->recordId
				|| command.recordGeneration != constraint->recordGeneration || command.targetObjectId != constraint->ownerObjectId
				|| command.objectGeneration != constraint->ownerObjectGeneration || command.componentGeneration != constraint->componentGeneration
				|| reset->resetGeneration <= constraint->resetGeneration) {
				return Rejected(PhysicsBackendErrorCode::StaleHandle, "The constraint reset identity or monotonic generation is stale.");
			}
			constraint->resetGeneration = reset->resetGeneration;
			constraint->enabled = true;
			if(!constraint->added) { impl->physicsSystem->AddConstraint(constraint->constraint); constraint->added = true; }
			return Success("The newer constraint reset generation re-enabled its Jolt solver record.");
		}
		if(command.type == PhysicsCommandType::MoveCharacter || command.type == PhysicsCommandType::JumpCharacter
			|| command.type == PhysicsCommandType::ResizeCharacter
			|| (command.type == PhysicsCommandType::Teleport && command.character.IsValid())) {
			const PhysicsCharacterMotionPayload* payload = std::get_if<PhysicsCharacterMotionPayload>(&command.payload);
			if(payload == nullptr) return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The character command payload is missing.");
			auto found = impl->characters.find(HandleKey(command.character));
			if(found == impl->characters.end() || found->second.handle != command.character || found->second.stagingToken != 0U
				|| found->second.objectId != command.targetObjectId || found->second.objectGeneration != command.objectGeneration
				|| found->second.componentGeneration != command.componentGeneration) {
				return Rejected(PhysicsBackendErrorCode::StaleHandle, "The character command identity is stale.");
			}
			if(found->second.lease.state != CharacterMotionLeaseState::Unleased
				|| command.characterMotionSource != CharacterMotionCommandSource::Legacy
				|| command.characterMotionEpoch != found->second.lease.motionEpoch) {
				return Rejected(PhysicsBackendErrorCode::OwnershipConflict,
					"The character command conflicts with the current motion lease or epoch.");
			}
			auto& intent = found->second.intent;
			switch(command.type) {
			case PhysicsCommandType::MoveCharacter:
				if(!payload->desiredVelocity.IsFinite()) return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The desired character velocity is invalid.");
				intent.desiredVelocity = payload->desiredVelocity;
				break;
			case PhysicsCommandType::JumpCharacter:
				if(!std::isfinite(payload->jumpSpeed) || payload->jumpSpeed < 0.0F) return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The requested character jump is invalid.");
				intent.jumpRequested = true;
				intent.jumpSpeed = payload->jumpSpeed;
				break;
			case PhysicsCommandType::ResizeCharacter:
				if(!std::isfinite(payload->resizeHeight) || payload->resizeHeight < 2.0F * found->second.radius) return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The requested character resize is invalid.");
				intent.resizeRequested = true;
				intent.resizeHeight = payload->resizeHeight;
				break;
			case PhysicsCommandType::Teleport:
				if(!payload->pose.IsFinite() || !IsUsableRotation(payload->pose.rotation)) return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The requested character teleport is invalid.");
				intent.teleportRequested = true;
				intent.pose = payload->pose;
				break;
			default:
				break;
			}
			intent.motionEpoch = command.characterMotionEpoch;
			intent.source = CharacterMotionCommandSource::Legacy;
			return Success("The virtual-character command intent was coalesced for the next fixed step.");
		}
		if(command.type == PhysicsCommandType::UpdateCharacter) {
			// Authoring reconciliation has already happened in PhysicsSystem's
			// protected snapshot stage. This queued marker must never write runtime
			// leased velocity or one-shot state through the body-command fallback.
			const auto found = impl->characters.find(HandleKey(command.character));
			if(found == impl->characters.end() || found->second.handle != command.character
				|| found->second.objectId != command.targetObjectId
				|| found->second.objectGeneration != command.objectGeneration
				|| found->second.componentGeneration != command.componentGeneration)
				return Rejected(PhysicsBackendErrorCode::StaleHandle, "The character configuration marker is stale.");
			if(command.characterMotionEpoch != found->second.lease.motionEpoch)
				return Rejected(PhysicsBackendErrorCode::OwnershipConflict,
					"The character configuration marker predates an authority change.");
			return Success("The character configuration was reconciled without modifying runtime motion.");
		}
		Impl::BodyRecord* record = impl->FindBodyByObject(command.targetObjectId);
		// Validate both object and component generations before touching provider state so a
		// recycled UUID slot cannot accept a delayed command from an earlier live object.
		if(record == nullptr || (command.objectGeneration != 0U
			&& command.objectGeneration != record->objectGeneration)
			|| (command.componentGeneration != 0U
			&& command.componentGeneration != record->componentGeneration)) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The command targets an absent or stale Jolt body.");
		}
		// Even a rejected or suppressed later command conservatively retires
		// this body's old trajectory authority before any provider write.
		record->kinematicAuthority.reset();
		if(command.effectiveTick != 0U) impl->contactListener.BeginTick(command.effectiveTick);
		JPH::BodyInterface& bodies = impl->physicsSystem->GetBodyInterface();
		switch(command.type) {
		case PhysicsCommandType::WakeBody:
			if(bodies.IsActive(record->bodyId)) return Success("Redundant wake command was suppressed.");
			bodies.ActivateBody(record->bodyId);
			break;
		case PhysicsCommandType::SleepBody:
			if(!bodies.IsActive(record->bodyId)) return Success("Redundant sleep command was suppressed.");
			bodies.DeactivateBody(record->bodyId);
			break;
		case PhysicsCommandType::ApplyForce:
		case PhysicsCommandType::ApplyAcceleration:
		case PhysicsCommandType::ApplyImpulse:
		case PhysicsCommandType::ApplyVelocityChange: {
			if(record->motionType != PhysicsMotionType::Dynamic || record->fullyLocked) {
				return Rejected(PhysicsBackendErrorCode::InvalidState,
					"Forces and impulses require a dynamic body with at least one unlocked degree of freedom.");
			}
			const PhysicsForcePayload* force = std::get_if<PhysicsForcePayload>(&command.payload);
			if(force == nullptr || !force->value.IsFinite() || !force->point.IsFinite()) {
				return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The force command payload is invalid.");
			}
			const bool impulse = command.type == PhysicsCommandType::ApplyImpulse
				|| command.type == PhysicsCommandType::ApplyVelocityChange;
			const bool massIndependent = command.type == PhysicsCommandType::ApplyAcceleration
				|| command.type == PhysicsCommandType::ApplyVelocityChange;
			const JPH::Vec3 value = ToJoltVector(force->value)
				* (massIndependent ? record->mass : 1.0F);
			if(impulse) {
				if(force->applyAtPoint) bodies.AddImpulse(record->bodyId, value, ToJoltPosition(force->point));
				else bodies.AddImpulse(record->bodyId, value);
			} else {
				if(force->applyAtPoint) bodies.AddForce(record->bodyId, value, ToJoltPosition(force->point));
				else bodies.AddForce(record->bodyId, value);
			}
			break;
		}
		case PhysicsCommandType::SetVelocity:
		case PhysicsCommandType::Teleport:
		case PhysicsCommandType::SetKinematicTarget: {
			const PhysicsMotionPayload* motion = std::get_if<PhysicsMotionPayload>(&command.payload);
			if(motion == nullptr || !motion->pose.IsFinite()
				|| !IsUsableRotation(motion->pose.rotation)
				|| !motion->linearVelocity.IsFinite() || !motion->angularVelocity.IsFinite()) {
				return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The motion command payload is invalid.");
			}
			if(command.type == PhysicsCommandType::SetKinematicTarget) {
				if(record->motionType != PhysicsMotionType::Kinematic
					|| !std::isfinite(motion->duration) || motion->duration <= 0.0F) {
					return Rejected(PhysicsBackendErrorCode::InvalidState,
						"Kinematic targets require a kinematic body and a positive fixed duration.");
				}
				JPH::RVec3 currentPosition;
				JPH::Quat currentRotation;
				bodies.GetPositionAndRotation(record->bodyId, currentPosition, currentRotation);
				const PhysicsVector3 currentLinearVelocity = FromJoltVector(bodies.GetLinearVelocity(record->bodyId));
				if(impl->NearlySame(PhysicsPose{FromJoltPosition(currentPosition), FromJoltRotation(currentRotation)}, motion->pose)
					&& impl->NearlySame(currentLinearVelocity, PhysicsVector3{})
					&& bodies.GetAngularVelocity(record->bodyId)==JPH::Vec3::sZero()) {
					return Success("Unchanged kinematic target was suppressed.");
				}
				const JPH::Quat providerTargetRotation = ToJoltRotation(motion->pose.rotation);
				bodies.MoveKinematic(
					record->bodyId,
					ToJoltPosition(motion->pose.position),
					providerTargetRotation,
					motion->duration);
				if(command.commandId&&impl->kinematicAuthoritySerial!=UINT64_MAX&&impl->kinematicUpdateSerial!=UINT64_MAX) {
					Impl::KinematicAuthority authority;authority.commandId=command.commandId;
					authority.authoritySerial=++impl->kinematicAuthoritySerial;
					authority.nextUpdateSerial=impl->kinematicUpdateSerial+1;
					authority.start={FromJoltPosition(currentPosition),FromJoltRotation(currentRotation)};
					authority.target=motion->pose;authority.duration=motion->duration;
					// The raw target authenticates the command claim. Translation
					// qualification compares the exact rotation Jolt receives.
					authority.providerTargetRotation=FromJoltRotation(providerTargetRotation);
					authority.velocity=FromJoltVector(bodies.GetLinearVelocity(record->bodyId));
					authority.angularVelocity=FromJoltVector(bodies.GetAngularVelocity(record->bodyId));
					record->kinematicAuthority=authority;
				}
				break;
			}
			if(command.type == PhysicsCommandType::SetVelocity) {
				JPH::Vec3 currentLinear;
				JPH::Vec3 currentAngular;
				bodies.GetLinearAndAngularVelocity(record->bodyId, currentLinear, currentAngular);
				if(impl->NearlySame(FromJoltVector(currentLinear), motion->linearVelocity)
					&& impl->NearlySame(FromJoltVector(currentAngular), motion->angularVelocity)) {
					return Success("Unchanged velocity command was suppressed.");
				}
			}
			if(command.type == PhysicsCommandType::Teleport) {
				bodies.SetPositionAndRotation(record->bodyId,
					ToJoltPosition(motion->pose.position), ToJoltRotation(motion->pose.rotation),
					JPH::EActivation::Activate);
			}
			bodies.SetLinearAndAngularVelocity(record->bodyId,
				ToJoltVector(motion->linearVelocity), ToJoltVector(motion->angularVelocity));
			break;
		}
		default:
			return Rejected(PhysicsBackendErrorCode::Unsupported,
				"This typed command is handled by a later backend story or a coarse lifecycle API.");
		}
		// Command-side changes must remain publishable even when the body is static or
		// goes to sleep before extraction. Active simulation membership is supplied by
		// Jolt; this compact set covers the complementary changed-body membership.
		record->pendingChange |= PhysicsBodyStateChangeMask::Updated;
		if(command.type == PhysicsCommandType::WakeBody) {
			record->pendingChange |= PhysicsBodyStateChangeMask::Awakened;
			impl->pendingCommandTransitions[HandleKey(record->handle)] = PhysicsEventType::Activated;
		} else if(command.type == PhysicsCommandType::SleepBody) {
			record->pendingChange |= PhysicsBodyStateChangeMask::Slept;
			impl->pendingCommandTransitions[HandleKey(record->handle)] = PhysicsEventType::Slept;
		}
		impl->dirtyBodyKeys.insert(HandleKey(record->handle));
		return impl->CheckProviderHealth()
			? Success("The typed command was applied at the protected boundary.")
			: ProviderFailure("Jolt reported a fatal failure while applying a command.", true);
	}

	PhysicsBackendResult JoltPhysicsBackend::Step(const PhysicsBackendStepRequest& request) {
		return StepInternal(request,nullptr);
	}
	PhysicsBackendResult JoltPhysicsBackend::ReadWaterBodyStates(std::span<const PhysicsStepParticipant> participants,std::span<PhysicsBackendBodyState> output) {
		std::lock_guard lock(impl->mutex);
		if(output.size()<participants.size())return Rejected(PhysicsBackendErrorCode::InvalidArgument,"Water body read output is too small.");
		for(const auto& participant:participants) {
			const auto* body=impl->FindBody(participant.body);
			if(!body||!body->added||!body->enabled||body->objectId!=participant.objectId||body->objectGeneration!=participant.objectGeneration
				||body->componentGeneration!=participant.componentGeneration)return Rejected(PhysicsBackendErrorCode::OwnershipConflict,"Water body read owner is stale.");
		}
		for(std::size_t i=0;i<participants.size();++i)
			if(!impl->ReadWaterBodyState(*impl->FindBody(participants[i].body),output[i]))return ProviderFailure("Water body property read is nonfinite.");
		return Success();
	}

	PhysicsBackendResult JoltPhysicsBackend::StepWithExternalForces(const PhysicsBackendStepRequest& request,PhysicsStepExternalForces& work) {
		return StepInternal(request,&work);
	}
	PhysicsBackendResult JoltPhysicsBackend::StepInternal(const PhysicsBackendStepRequest& request,PhysicsStepExternalForces* work) {
		std::lock_guard lock(impl->mutex);
		if(work) {work->forcesAccepted=work->completed=false;work->completedTick=0;}
		if(work)for(auto& row:work->kinematicResults)row={};
		if(work)for(auto& row:work->dynamicResults)row={};

		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(request.world, impl->worldConfiguration.world)
			|| request.tick == 0U || !std::isfinite(request.deltaTime) || request.deltaTime <= 0.0F
			|| request.collisionSteps == 0U) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The fixed-step request is invalid or stale.");
		}
		if(work) {
			if(request.collisionSteps!=1||work->frame!=impl->worldConfiguration.frame||!work->frame.IsValid()
				||work->pre.size()<work->participants.size()||work->post.size()<work->participants.size()
				||work->forceCount>work->forces.size()||!std::isfinite(work->maximumLocalDistanceMetres)
				||work->maximumLocalDistanceMetres<=0||work->maximumLocalDistanceMetres>8192.0)
				return Rejected(PhysicsBackendErrorCode::InvalidArgument,"External step spans or exact frame are invalid.");
			if(work->participants.empty()&&(work->observer||work->forceCount))
				return Rejected(PhysicsBackendErrorCode::InvalidArgument,"Empty Water clock ticks cannot contain an observer or force terms.");
			if(impl->forceLedgerWorld!=request.world||request.tick<=impl->latestCompletedStep||request.tick<=impl->latestExternalAttempt)
				return Rejected(PhysicsBackendErrorCode::OwnershipConflict,"External force step is stale or already attempted.");
			if((!work->kinematicClaims.empty()&&work->kinematicResults.size()<work->participants.size())
				||work->kinematicClaims.size()>work->participants.size())
				return Rejected(PhysicsBackendErrorCode::InvalidArgument,"Kinematic receipt spans exceed reserved participants.");
			if(work->dynamicRequests.size()!=work->dynamicResults.size()
				||(!work->dynamicRequests.empty()&&work->dynamicRequests.size()!=work->participants.size()))
				return Rejected(PhysicsBackendErrorCode::InvalidArgument,"Dynamic receipt spans do not match participants.");
			// Validate every immutable participant before reading output or writing
			// the first force. A valid sibling cannot be partly admitted.
			for(std::size_t i=0;i<work->participants.size();++i) {
				const auto& p=work->participants[i];const auto* body=impl->FindBody(p.body);
				if(!body||!body->added||!body->enabled||p.objectId==TerraEngine::EMPTY_UUID||!p.objectGeneration||!p.componentGeneration
					||body->objectId!=p.objectId||body->objectGeneration!=p.objectGeneration||body->componentGeneration!=p.componentGeneration)
					return Rejected(PhysicsBackendErrorCode::StaleHandle,"External participant lifetime is stale.");
				if(!work->dynamicRequests.empty()&&(work->dynamicRequests[i]>1
					|| (work->dynamicRequests[i]&&body->motionType!=PhysicsMotionType::Dynamic)))
					return Rejected(PhysicsBackendErrorCode::InvalidArgument,"Dynamic trajectory requested for an incompatible participant.");
				for(std::size_t j=0;j<i;++j) if(work->participants[j].body==p.body)
					return Rejected(PhysicsBackendErrorCode::InvalidArgument,"External participants contain duplicate handles.");
			}
		}

		try {
			PhysicsBackendProfileScope profile("Physics: Jolt Fixed Step");
			std::shared_ptr<JoltDynamicSweepObserver> dynamicObserver;
			const auto readParticipants=[&](std::span<PhysicsBackendBodyState> output) {
				if(!work) return true;
				auto& bodies=impl->physicsSystem->GetBodyInterface();
				for(std::size_t i=0;i<work->participants.size();++i) {
					const auto* body=impl->FindBody(work->participants[i].body);
					if(!impl->ReadWaterBodyState(*body,output[i]))return false;
				}
				return true;
			};
			if(work) {
				if(!readParticipants(work->pre)) return Rejected(PhysicsBackendErrorCode::ProviderFailure,"External pre-step read is nonfinite.");
				if(std::find(work->dynamicRequests.begin(),work->dynamicRequests.end(),1)!=work->dynamicRequests.end()) {
					// Reserve all observation rows before any provider force is applied.
#if defined(TERRAENGINE_JOLT_OBSERVED_STEP_JOBS)
					dynamicObserver=std::make_shared<JoltDynamicSweepObserver>(*impl->physicsSystem,work->participants.size());
#endif
					for(std::size_t i=0;i<work->dynamicRequests.size();++i)if(work->dynamicRequests[i]) {
						auto& row=work->dynamicResults[i];
						row.participant=work->participants[i];
						row.frame=work->frame;row.request=request;row.pre=work->pre[i];
						row.status=PhysicsDynamicTrajectoryStatus::Unavailable;
						if(dynamicObserver)dynamicObserver->Bind(i,impl->FindBody(row.participant.body)->bodyId);
					}
				}
				for(std::size_t i=0;i<work->participants.size()&&!work->kinematicClaims.empty();++i) {
					auto& proof=work->kinematicResults[i];const auto& participant=work->participants[i];
					const auto claim=std::find_if(work->kinematicClaims.begin(),work->kinematicClaims.end(),[&](const auto& row){return row.participant.body==participant.body;});
					if(claim==work->kinematicClaims.end())continue;
					proof.participant=participant;proof.frame=work->frame;proof.request=request;
					proof.commandId=claim->commandId;proof.acceptedBoundaryTick=claim->acceptedBoundaryTick;
					proof.status=PhysicsKinematicTrajectoryStatus::Stale;
					const auto* body=impl->FindBody(participant.body);
					if(!body->kinematicAuthority)continue;
					const auto& authority=*body->kinematicAuthority;const auto& pre=work->pre[i];
					if(claim->commandId!=authority.commandId||claim->participant.objectId!=participant.objectId
						||claim->participant.objectGeneration!=participant.objectGeneration||claim->participant.componentGeneration!=participant.componentGeneration
						||claim->frame!=work->frame||claim->duration!=authority.duration||claim->target.position!=authority.target.position||claim->target.rotation!=authority.target.rotation
						||impl->kinematicUpdateSerial==UINT64_MAX||authority.nextUpdateSerial!=impl->kinematicUpdateSerial+1
						||pre.pose.position!=authority.start.position||pre.pose.rotation!=authority.start.rotation
						||pre.linearVelocity!=authority.velocity||pre.angularVelocity!=authority.angularVelocity)continue;
					proof.status=PhysicsKinematicTrajectoryStatus::Unsupported;
					const auto& omega=pre.angularVelocity;
					const auto& startRotation=pre.pose.rotation;
					const auto& targetRotation=authority.providerTargetRotation;
					const bool yawOnly=omega.y!=0&&omega.x==0&&omega.z==0&&startRotation.x==0&&startRotation.z==0
						&&targetRotation.x==0&&targetRotation.z==0;
					const bool fixedRotation=omega==PhysicsVector3{}&&startRotation==targetRotation;
					if(body->motionType!=PhysicsMotionType::Kinematic||request.collisionSteps!=1||request.deltaTime!=authority.duration
						||request.deltaTime>.1f||(!fixedRotation&&!yawOnly))continue;
					bool constrained=false;for(const auto& [key,constraint]:impl->constraints)
						if(constraint.added&&(constraint.bodyA==body->handle||constraint.bodyB==body->handle)){constrained=true;break;}
					if(constrained)continue;
					JPH::BodyLockRead locked(impl->physicsSystem->GetBodyLockInterface(),body->bodyId);
					if(!locked.Succeeded()||locked.GetBody().GetMotionProperties()->GetAllowedDOFs()!=JPH::EAllowedDOFs::All)continue;
					// A centered shape keeps its authored origin fixed during Jolt's rotation
					// phase. Offset centers need their own swept-position proof.
					if(yawOnly&&locked.GetBody().GetShape()->GetCenterOfMass()!=JPH::Vec3::sZero())continue;
					const auto extent=locked.GetBody().GetShape()->GetWorldSpaceBounds(locked.GetBody().GetCenterOfMassTransform(),JPH::Vec3::sOne()).GetExtent();
					proof.worldHalfExtents=FromJoltVector(extent);
					if(!proof.worldHalfExtents.IsFinite()||proof.worldHalfExtents.x<=0||proof.worldHalfExtents.y<=0||proof.worldHalfExtents.z<=0)continue;
					proof.participant=participant;proof.frame=work->frame;proof.request=request;proof.target=authority.target;proof.pre=pre;
					proof.commandId=claim->commandId;proof.acceptedBoundaryTick=claim->acceptedBoundaryTick;proof.nativeAuthoritySerial=authority.authoritySerial;
					proof.targetAccepted=true;proof.continuation=authority.continuation;
				}
				if(work->observer) {
					work->forceCount=0;
					const auto prepared=work->observer->Prepare(request,work->pre.first(work->participants.size()),work->forces,work->forceCount);
					if(prepared!=PhysicsStepForcePreparation::Ready||work->forceCount>work->forces.size())
						return Rejected(PhysicsBackendErrorCode::CapacityExceeded,"External force kernel rejected or exceeded reserved storage.");
				}
				for(const auto& force:work->forces.first(work->forceCount)) {
					if(force.participantIndex>=work->participants.size()||!force.newtons.IsFinite()||!force.localFramePoint.IsFinite())
						return Rejected(PhysicsBackendErrorCode::InvalidArgument,"External force term is invalid.");
					const auto* body=impl->FindBody(work->participants[force.participantIndex].body);
					if(body->motionType!=PhysicsMotionType::Dynamic||body->fullyLocked)
						return Rejected(PhysicsBackendErrorCode::InvalidState,"External forces require a qualified dynamic body.");
					const auto& p=force.localFramePoint;
					if(double(p.x)*p.x+double(p.y)*p.y+double(p.z)*p.z>work->maximumLocalDistanceMetres*work->maximumLocalDistanceMetres)
						return Rejected(PhysicsBackendErrorCode::InvalidArgument,"External force point exceeds exact local frame radius.");
				}
				// Check summed force/torque in double before any float accumulator
				// write. Multiple individually finite terms must not overflow Jolt.
				for(std::size_t participant=0;participant<work->participants.size();++participant) {
					const auto* body=impl->FindBody(work->participants[participant].body);
					const auto center=impl->physicsSystem->GetBodyInterface().GetCenterOfMassPosition(body->bodyId);
					double fx=0,fy=0,fz=0,tx=0,ty=0,tz=0;
					for(const auto& force:work->forces.first(work->forceCount)) if(force.participantIndex==participant) {
						const double x=double(force.localFramePoint.x)-center.GetX(),y=double(force.localFramePoint.y)-center.GetY(),z=double(force.localFramePoint.z)-center.GetZ();
						fx+=force.newtons.x;fy+=force.newtons.y;fz+=force.newtons.z;
						tx+=y*force.newtons.z-z*force.newtons.y;ty+=z*force.newtons.x-x*force.newtons.z;tz+=x*force.newtons.y-y*force.newtons.x;
						// Validate every prefix: later cancellation must not hide an
						// intermediate overflow in Jolt's sequential AddForce calls.
						for(double value:{fx,fy,fz,tx,ty,tz}) if(!std::isfinite(value)||std::abs(value)>double(std::numeric_limits<float>::max())*.5)
							return Rejected(PhysicsBackendErrorCode::InvalidArgument,"External batch force or torque exceeds finite accumulator range.");
					}
				}
				// No allocations, owner lookup failures or validation remain between
				// first AddForce and actual Update. Jolt integrates Newtons once; no dt multiplier.
				impl->latestExternalAttempt=request.tick;
				work->forcesAccepted=!work->participants.empty();
				// Force activation callbacks belong to this tick, before Update.
				impl->contactListener.BeginTick(request.tick);
				auto& bodies=impl->physicsSystem->GetBodyInterface();
				for(const auto& force:work->forces.first(work->forceCount)) {
					const auto* body=impl->FindBody(work->participants[force.participantIndex].body);
					bodies.AddForce(body->bodyId,ToJoltVector(force.newtons),ToJoltPosition(force.localFramePoint),force.wake?JPH::EActivation::Activate:JPH::EActivation::DontActivate);
				}
			}

			const std::size_t firstNewEvent = impl->pendingEvents.size();
			impl->contactListener.BeginTick(request.tick);
			// One serial for the one actual world Update, never one per actor.
			if(impl->kinematicUpdateSerial!=UINT64_MAX)++impl->kinematicUpdateSerial;
			struct ObserverRegistration {
				PhysicsJobAdapter* adapter=nullptr;
				~ObserverRegistration(){if(adapter)adapter->SetStepObserver({});}
			} registration;
			if(dynamicObserver) {
				registration.adapter=impl->jobAdapter.get();
				registration.adapter->SetStepObserver(dynamicObserver);
			}
			const JPH::EPhysicsUpdateError errors = impl->physicsSystem->Update(
				request.deltaTime,
				static_cast<int>(request.collisionSteps),
				impl->temporaryAllocator.get(),
				impl->jobAdapter.get());
			impl->jobAdapter->WaitForIdle();
			std::uint64_t dropped = 0U;
			impl->ConvertRawEvents(impl->contactListener.Drain(dropped), dropped);
			impl->PublishCommandTransitions(request.tick, firstNewEvent);
			for(std::size_t index = firstNewEvent; index < impl->pendingEvents.size(); ++index) {
				const PhysicsEvent& event = impl->pendingEvents[index];
				Impl::BodyRecord* body = impl->FindBody(event.first.body);
				if(body == nullptr) continue;
				if(event.type == PhysicsEventType::Activated) {
					body->pendingChange |= PhysicsBodyStateChangeMask::Awakened;
				} else if(event.type == PhysicsEventType::Slept) {
					body->pendingChange |= PhysicsBodyStateChangeMask::Slept;
				}
				impl->dirtyBodyKeys.insert(HandleKey(body->handle));
			}
			if(errors != JPH::EPhysicsUpdateError::None) {
				return ProviderFailure("Jolt exhausted one or more configured contact/body-pair capacities.");
			}
			if(work&&!readParticipants(work->post)) return ProviderFailure("External post-step read is nonfinite.");
			if(dynamicObserver&&impl->CheckProviderHealth()&&impl->kinematicUpdateSerial!=UINT64_MAX) {
				for(std::size_t i=0;i<work->dynamicRequests.size();++i)if(work->dynamicRequests[i]) {
					auto& proof=work->dynamicResults[i];
					proof.post=work->post[i];
					if(!dynamicObserver->Read(i,request.deltaTime,proof))continue;
					proof.nativeAuthoritySerial=impl->kinematicUpdateSerial;
					proof.completed=true;proof.status=PhysicsDynamicTrajectoryStatus::Completed;
				}
			}
			if(work&&!work->kinematicClaims.empty()&&impl->CheckProviderHealth())
				for(std::size_t i=0;i<work->participants.size();++i) {
					auto& proof=work->kinematicResults[i];if(!proof.targetAccepted)continue;
					const auto& post=work->post[i];auto* body=impl->FindBody(proof.participant.body);
					if(post.motionType!=PhysicsMotionType::Kinematic||post.angularVelocity!=proof.pre.angularVelocity
						||post.linearVelocity!=proof.pre.linearVelocity)continue;
					// Jolt applies AddRotationStep before its linear translation. Check
					// the exact native rotation so a corrected pose cannot certify the line.
					const auto& before=proof.pre.pose.rotation;
					const JPH::Quat start(before.x,before.y,before.z,before.w);
					const auto angle=ToJoltVector(proof.pre.angularVelocity)*request.deltaTime;
					const auto length=angle.Length();
					const auto expected=length>1.0e-6f?(JPH::Quat::sRotation(angle/length,length)*start).Normalized():start;
					if(post.pose.rotation!=FromJoltRotation(expected))continue;
					proof.post=post;proof.completed=true;proof.status=PhysicsKinematicTrajectoryStatus::Completed;
					// Native fixed velocity persists until another ordinary command.
					// Retain only this exact actual post owner for the next Update.
					if(body&&body->kinematicAuthority&&impl->kinematicUpdateSerial!=UINT64_MAX) {
						body->kinematicAuthority->start=post.pose;body->kinematicAuthority->nextUpdateSerial=impl->kinematicUpdateSerial+1;
						body->kinematicAuthority->continuation=true;
					}
				}
			if(impl->CheckProviderHealth()) {
				impl->latestCompletedStep=std::max(impl->latestCompletedStep,request.tick);
				if(work) {work->completed=true;work->completedTick=request.tick;}
			}

			return impl->CheckProviderHealth()
				? Success("The Jolt fixed step completed and all jobs joined.")
				: ProviderFailure("Jolt reported a fatal failure during simulation.", true);
		} catch(const std::exception& exception) {
			impl->healthy.store(false, std::memory_order_release);
			return ProviderFailure(std::string("Jolt simulation failed: ") + exception.what(), true);
		} catch(...) {
			impl->healthy.store(false, std::memory_order_release);
			return ProviderFailure("Jolt simulation failed with an unknown exception.", true);
		}
	}

	PhysicsBackendQueryResult JoltPhysicsBackend::Query(const PhysicsBackendQueryRequest& request) const {
		std::shared_lock lock(impl->mutex);
		return QueryLocked(request);
	}

	PhysicsBackendOwnershipObservation JoltPhysicsBackend::OwnershipForTesting() const
	{
		std::shared_lock lock(impl->mutex);
		// Staging tokens are actual record state, not estimated allocator counts.
		const auto stagedShapes = std::count_if(impl->shapes.begin(), impl->shapes.end(),
			[](const auto& item) { return item.second.stagingToken != 0u; });
		const auto stagedBodies = std::count_if(impl->bodies.begin(), impl->bodies.end(),
			[](const auto& item) { return item.second.stagingToken != 0u; });
		return {impl->shapes.size(), impl->bodies.size(), static_cast<std::size_t>(stagedShapes),
			static_cast<std::size_t>(stagedBodies), impl->shapeCache.size()};
	}

	std::optional<PhysicsShapeMemoryObservation> JoltPhysicsBackend::ShapeMemoryForTesting(PhysicsShapeHandle handle) const
	{
		std::shared_lock lock(impl->mutex);
		const auto found = impl->shapes.find(HandleKey(handle));
		if(!HandleMatchesWorld(handle, impl->worldConfiguration.world) || found == impl->shapes.end()
			|| found->second.handle != handle || found->second.stagingToken != 0u || !found->second.shape) return std::nullopt;
		JPH::Shape::VisitedShapes visited;
		const auto stats = found->second.shape->GetStatsRecursive(visited);
		const auto subtype = found->second.shape->GetSubType();
		const auto representation = subtype == JPH::EShapeSubType::HeightField ? PhysicsShapeRepresentation::HeightField
			: subtype == JPH::EShapeSubType::Mesh ? PhysicsShapeRepresentation::TriangleMesh
			: subtype == JPH::EShapeSubType::Empty ? PhysicsShapeRepresentation::Empty : PhysicsShapeRepresentation::Other;
		return PhysicsShapeMemoryObservation{stats.mSizeBytes, stats.mNumTriangles, impl->shapeCache.size(), representation};
	}

	std::optional<CharacterShapeDimensions> JoltPhysicsBackend::CharacterDimensionsForTesting(PhysicsCharacterHandle handle) const
	{
		std::shared_lock lock(impl->mutex);
		const auto found = impl->characters.find(HandleKey(handle));
		if(!HandleMatchesWorld(handle, impl->worldConfiguration.world) || found == impl->characters.end()
			|| found->second.handle != handle || !found->second.committed) return std::nullopt;
		return CharacterShapeDimensions{found->second.radius, found->second.height};
	}

	std::optional<CharacterResizeObservation> JoltPhysicsBackend::LatestCharacterResize(PhysicsCharacterHandle handle) const
	{
		std::shared_lock lock(impl->mutex);
		const auto found = impl->characters.find(HandleKey(handle));
		if(!HandleMatchesWorld(handle, impl->worldConfiguration.world) || found == impl->characters.end()
			|| found->second.handle != handle || !found->second.committed) return std::nullopt;
		return found->second.latestResize;
	}

	PhysicsBackendResult JoltPhysicsBackend::QueryBatch(
		std::span<const PhysicsBackendQueryRequest> requests,
		std::span<PhysicsBackendQueryResult> results) const {
		if(requests.size() != results.size()) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument,
				"The Jolt query batch has mismatched request and result spans.");
		}
		// Simulation has already joined before query publication. Holding one shared
		// lock across this immutable packet removes per-query lock traffic without
		// allowing lifecycle mutation to interleave between members.
		std::shared_lock lock(impl->mutex);
		for(std::size_t index = 0U; index < requests.size(); ++index) {
			results[index] = QueryLocked(requests[index]);
		}
		return Success("The bounded Jolt query batch completed.");
	}

	PhysicsBackendQueryResult JoltPhysicsBackend::QueryLocked(
		const PhysicsBackendQueryRequest& request) const {
		PhysicsBackendQueryResult result;
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) {
			result.result = ready;
			return result;
		}
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(request.world, impl->worldConfiguration.world)
			|| !request.pose.IsFinite() || !request.direction.IsFinite()
			|| !IsUsableRotation(request.pose.rotation)
			|| !std::isfinite(request.distance) || request.distance < 0.0F
			|| request.maximumHits == 0U
			|| request.maximumHits > impl->worldConfiguration.settings.maxHitsPerQuery
			|| request.filter.bodyTypes == PhysicsQueryBodyTypeMask::None) {
			result.result = Rejected(PhysicsBackendErrorCode::InvalidArgument, "The query request is invalid or stale.");
			return result;
		}

		const float directionLength = std::sqrt(
			request.direction.x * request.direction.x
			+ request.direction.y * request.direction.y
			+ request.direction.z * request.direction.z);
		const bool cast = request.kind == PhysicsQueryKind::RayCast
			|| request.kind == PhysicsQueryKind::ShapeCast;
		const bool shaped = request.kind == PhysicsQueryKind::ShapeCast
			|| request.kind == PhysicsQueryKind::Overlap;
		if((cast && (directionLength <= 0.0F || request.distance <= 0.0F
				|| request.distance > impl->worldConfiguration.settings.maxCastDistance))
			|| (shaped && (!request.shapeExtent.IsFinite()
				|| request.shapeExtent.x <= 0.0F || request.shapeExtent.y <= 0.0F || request.shapeExtent.z <= 0.0F
				|| request.shapeExtent.x > impl->worldConfiguration.settings.maxShapeExtent
				|| request.shapeExtent.y > impl->worldConfiguration.settings.maxShapeExtent
				|| request.shapeExtent.z > impl->worldConfiguration.settings.maxShapeExtent))) {
			result.result = Rejected(PhysicsBackendErrorCode::InvalidArgument,
				"The query direction, distance, or shape extent is outside project limits.");
			return result;
		}

		class TerraQueryBodyFilter final : public JPH::BodyFilter {
		public:
			TerraQueryBodyFilter(const Impl& owner, const PhysicsQueryFilter& filter)
				: owner(owner), filter(filter) {
			}

			bool ShouldCollide(const JPH::BodyID& bodyId) const override {
				const Impl::BodyRecord* body = owner.FindBodyByJoltId(bodyId);
				if(body == nullptr || (!filter.includeSensors && body->sensor)) return false;
				if(filter.excludedBody.IsValid() && body->handle == filter.excludedBody) return false;
				if(filter.excludedObjectId != TerraEngine::EMPTY_UUID
					&& body->objectId == filter.excludedObjectId
					&& (filter.excludedObjectGeneration == 0U
						|| filter.excludedObjectGeneration == body->objectGeneration)) return false;
				switch(body->motionType) {
				case PhysicsMotionType::Static:
					return HasFlag(filter.bodyTypes, PhysicsQueryBodyTypeMask::Static);
				case PhysicsMotionType::Dynamic:
					return HasFlag(filter.bodyTypes, PhysicsQueryBodyTypeMask::Dynamic);
				case PhysicsMotionType::Kinematic:
					return HasFlag(filter.bodyTypes, PhysicsQueryBodyTypeMask::Kinematic);
				}
				return false;
			}

			bool ShouldCollideLocked(const JPH::Body& body) const override {
				return ShouldCollide(body.GetID());
			}

		private:
			const Impl& owner;
			const PhysicsQueryFilter& filter;
		};

		const QueryObjectLayerFilter objectFilter(request.filter.collisionMask);
		const TerraQueryBodyFilter bodyFilter(*impl, request.filter);
		const JPH::NarrowPhaseQuery& query = impl->physicsSystem->GetNarrowPhaseQuery();
		const JPH::BodyInterface& bodies = impl->physicsSystem->GetBodyInterface();
		const std::uint32_t providerLimit = request.hitMode == PhysicsQueryHitMode::All
			? request.maximumHits : 1U;
		result.hits.reserve(providerLimit);

		const auto appendHit = [&](
			JPH::BodyID bodyId,
			JPH::SubShapeID subShape,
			PhysicsVector3 position,
			PhysicsVector3 normal,
			float distance,
			float fraction) {
			const Impl::BodyRecord* body = impl->FindBodyByJoltId(bodyId);
			if(body == nullptr) return;
			const std::uint64_t subShapeData = bodies.GetShape(bodyId)->GetSubShapeUserData(subShape);
			const bool sensor = body->sensor || (subShapeData & (1ULL << 63U)) != 0ULL;
			if(sensor && !request.filter.includeSensors) return;
			PhysicsBackendQueryHit converted;
			converted.body = body->handle;
			converted.objectId = body->objectId;
			converted.objectGeneration = body->objectGeneration;
			converted.componentGeneration = body->componentGeneration;
			converted.position = position;
			converted.normal = normal;
			converted.distance = std::max(0.0F, distance);
			converted.fraction = std::max(0.0F, fraction);
			converted.subShapeKey = subShape.GetValue();
			converted.collisionLayer = body->collisionLayer;
			converted.motionType = body->motionType;
			converted.sensor = sensor;
			result.hits.push_back(std::move(converted));
		};

		const auto surfaceNormal = [&](JPH::BodyID bodyId, JPH::SubShapeID subShape, JPH::RVec3Arg position) {
			return FromJoltVector(bodies.GetTransformedShape(bodyId)
				.GetWorldSpaceSurfaceNormal(subShape, position));
		};

		if(request.kind == PhysicsQueryKind::RayCast) {
			const PhysicsVector3 normalized{
				request.direction.x / directionLength,
				request.direction.y / directionLength,
				request.direction.z / directionLength};
			const JPH::RRayCast ray(
				ToJoltPosition(request.pose.position), ToJoltVector(normalized) * request.distance);
			JPH::RayCastSettings settings;
			if(request.hitMode == PhysicsQueryHitMode::Any) {
				JPH::AnyHitCollisionCollector<JPH::CastRayCollector> collector;
				query.CastRay(ray, settings, collector, {}, objectFilter, bodyFilter);
				if(collector.HadHit()) {
					const JPH::RVec3 position = ray.GetPointOnRay(collector.mHit.mFraction);
					appendHit(collector.mHit.mBodyID, collector.mHit.mSubShapeID2,
						FromJoltPosition(position), surfaceNormal(collector.mHit.mBodyID, collector.mHit.mSubShapeID2, position),
						collector.mHit.mFraction * request.distance, collector.mHit.mFraction);
				}
			} else if(request.hitMode == PhysicsQueryHitMode::Closest) {
				JPH::ClosestHitCollisionCollector<JPH::CastRayCollector> collector;
				query.CastRay(ray, settings, collector, {}, objectFilter, bodyFilter);
				if(collector.HadHit()) {
					const JPH::RVec3 position = ray.GetPointOnRay(collector.mHit.mFraction);
					appendHit(collector.mHit.mBodyID, collector.mHit.mSubShapeID2,
						FromJoltPosition(position), surfaceNormal(collector.mHit.mBodyID, collector.mHit.mSubShapeID2, position),
						collector.mHit.mFraction * request.distance, collector.mHit.mFraction);
				}
			} else {
				BoundedHitCollector<JPH::CastRayCollector> collector(providerLimit);
				query.CastRay(ray, settings, collector, {}, objectFilter, bodyFilter);
				result.truncated = collector.truncated;
				for(const JPH::RayCastResult& hit : collector.hits) {
					const JPH::RVec3 position = ray.GetPointOnRay(hit.mFraction);
					appendHit(hit.mBodyID, hit.mSubShapeID2, FromJoltPosition(position),
						surfaceNormal(hit.mBodyID, hit.mSubShapeID2, position),
						hit.mFraction * request.distance, hit.mFraction);
				}
			}
		} else if(request.kind == PhysicsQueryKind::ShapeCast || request.kind == PhysicsQueryKind::Overlap) {
			JPH::ShapeSettings::ShapeResult shapeResult = JPH::BoxShapeSettings(ToJoltVector(request.shapeExtent)).Create();
			if(!shapeResult.IsValid()) {
				result.result = ProviderFailure("Jolt rejected the bounded query box shape.");
				return result;
			}
			const JPH::RefConst<JPH::Shape> shape = shapeResult.Get();
			const JPH::RMat44 transform = JPH::RMat44::sRotationTranslation(
				ToJoltRotation(request.pose.rotation), ToJoltPosition(request.pose.position));
			if(request.kind == PhysicsQueryKind::ShapeCast) {
				const PhysicsVector3 normalized{
					request.direction.x / directionLength,
					request.direction.y / directionLength,
					request.direction.z / directionLength};
				const JPH::RShapeCast shapeCast = JPH::RShapeCast::sFromWorldTransform(
					shape, JPH::Vec3::sOne(), transform, ToJoltVector(normalized) * request.distance);
				JPH::ShapeCastSettings settings;
				BoundedHitCollector<JPH::CastShapeCollector> collector(providerLimit);
				query.CastShape(shapeCast, settings, JPH::RVec3::sZero(), collector, {}, objectFilter, bodyFilter);
				result.truncated = collector.truncated;
				for(const JPH::ShapeCastResult& hit : collector.hits) {
					JPH::Vec3 normal = -hit.mPenetrationAxis;
					if(normal.LengthSq() > 1.0e-12F) normal = normal.Normalized();
					else normal = ToJoltVector(surfaceNormal(hit.mBodyID2, hit.mSubShapeID2, JPH::RVec3(hit.mContactPointOn2)));
					appendHit(hit.mBodyID2, hit.mSubShapeID2, FromJoltVector(hit.mContactPointOn2),
						FromJoltVector(normal), hit.mFraction * request.distance, hit.mFraction);
				}
			} else {
				JPH::CollideShapeSettings settings;
				BoundedHitCollector<JPH::CollideShapeCollector> collector(providerLimit);
				query.CollideShape(shape, JPH::Vec3::sOne(), transform, settings,
					JPH::RVec3::sZero(), collector, {}, objectFilter, bodyFilter);
				result.truncated = collector.truncated;
				for(const JPH::CollideShapeResult& hit : collector.hits) {
					JPH::Vec3 normal = -hit.mPenetrationAxis;
					if(normal.LengthSq() > 1.0e-12F) normal = normal.Normalized();
					else normal = ToJoltVector(surfaceNormal(hit.mBodyID2, hit.mSubShapeID2, JPH::RVec3(hit.mContactPointOn2)));
					appendHit(hit.mBodyID2, hit.mSubShapeID2, FromJoltVector(hit.mContactPointOn2),
						FromJoltVector(normal), 0.0F, 0.0F);
				}
			}
		} else if(request.kind == PhysicsQueryKind::Point) {
			BoundedHitCollector<JPH::CollidePointCollector> collector(providerLimit);
			const JPH::RVec3 point = ToJoltPosition(request.pose.position);
			query.CollidePoint(point, collector, {}, objectFilter, bodyFilter);
			result.truncated = collector.truncated;
			for(const JPH::CollidePointResult& hit : collector.hits) {
				appendHit(hit.mBodyID, hit.mSubShapeID2, request.pose.position,
					surfaceNormal(hit.mBodyID, hit.mSubShapeID2, point), 0.0F, 0.0F);
			}
		}

		std::sort(result.hits.begin(), result.hits.end(), [](const PhysicsBackendQueryHit& left, const PhysicsBackendQueryHit& right) {
			if(left.distance != right.distance) return left.distance < right.distance;
			if(left.objectId != right.objectId) return left.objectId < right.objectId;
			return left.subShapeKey < right.subShapeKey;
		});
		result.result = Success("The bounded Jolt 5.6 query completed.");
		return result;
	}

	PhysicsBackendResult JoltPhysicsBackend::Extract(PhysicsBackendExtraction& extraction) const {
		PhysicsBackendExtractionRequest request;
		request.world = extraction.world;
		request.tick = extraction.tick;
		request.selection = PhysicsBackendExtractionSelection::FullState;
		request.fields = PhysicsBodyStateFieldMask::All;
		request.fullState = true;
		return Extract(request, extraction);
	}

	PhysicsBackendResult JoltPhysicsBackend::ReserveAdmission(
		const PhysicsBackendAdmissionReservation& reservation,
		PhysicsBackendPreparedAdmission& prepared) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(!reservation.IsValid() || reservation.world != impl->worldConfiguration.world) {
			return Rejected(PhysicsBackendErrorCode::StaleWorld,
				"The provider admission reservation targets an invalid or stale world.");
		}
		// Reject impossible body capacity before creating a staging token or growing
		// any container. This makes reservation failure atomic and prevents a hostile
		// or accidental oversized batch from allocating memory it can never commit.
		const std::uint64_t requestedBodies = static_cast<std::uint64_t>(impl->bodies.size())
			+ reservation.bodyCount;
		const std::uint64_t requestedCharacters = static_cast<std::uint64_t>(impl->characters.size())
			+ reservation.characterCount;
		if(requestedBodies > impl->worldConfiguration.maximumBodies) {
			return Rejected(PhysicsBackendErrorCode::CapacityExceeded,
				"The provider admission reservation exceeds the active world's body capacity.");
		}
		if(requestedCharacters > impl->worldConfiguration.maximumBodies) {
			return Rejected(PhysicsBackendErrorCode::CapacityExceeded,
				"The provider admission reservation exceeds the active world's virtual-character capacity.");
		}
		PhysicsBackendStagingToken staging;
		const PhysicsBackendResult staged = impl->EnsureStaging(staging, reservation.world);
		if(!staged.Succeeded()) return staged;
		auto found = impl->staging.find(staging.value);
		if(found == impl->staging.end()) return ProviderFailure("The reserved staging record was not created.");
		found->second.shapeKeys.reserve(reservation.shapeCount);
		found->second.bodyKeys.reserve(reservation.bodyCount);
		found->second.constraintKeys.reserve(reservation.constraintCount);
		found->second.characterKeys.reserve(reservation.characterCount);
		impl->shapes.reserve(impl->shapes.size() + reservation.shapeCount);
		impl->bodies.reserve(impl->bodies.size() + reservation.bodyCount);
		// These indexes become visible only after CommitStaging, but reserving their
		// exact copied admission capacity here prevents repeated rehashes while a
		// large transaction transfers its already-staged body identities.
		impl->bodyIdToKey.reserve(impl->bodyIdToKey.size() + reservation.bodyCount);
		impl->bodyObjectToKey.reserve(impl->bodyObjectToKey.size() + reservation.bodyCount);
		impl->dirtyBodyKeys.reserve(impl->dirtyBodyKeys.size() + reservation.bodyCount);
		impl->pendingCommandTransitions.reserve(
			impl->pendingCommandTransitions.size() + reservation.bodyCount);
		impl->bodyOrder.reserve(impl->bodyOrder.size() + reservation.bodyCount);
		impl->bodyOrderIndices.reserve(impl->bodyOrderIndices.size() + reservation.bodyCount);
		impl->constraints.reserve(impl->constraints.size() + reservation.constraintCount);
		impl->characters.reserve(impl->characters.size() + reservation.characterCount);
		impl->constraintOrder.reserve(impl->constraintOrder.size() + reservation.constraintCount);
		impl->characterOrder.reserve(impl->characterOrder.size() + reservation.characterCount);
		prepared.staging = staging;
		prepared.reservedShapes = reservation.shapeCount;
		prepared.reservedBodies = reservation.bodyCount;
		prepared.reservedConstraints = reservation.constraintCount;
		prepared.reservedCharacters = reservation.characterCount;
		// Four staging vectors, four primary maps, six body publication indexes, and
		// two stable secondary orders are the engine-owned reservation sites.
		prepared.stagingAllocationCount = 16U;
		return Success("Provider admission storage was reserved before staging dependencies.");
	}

	PhysicsBackendResult JoltPhysicsBackend::Extract(
		const PhysicsBackendFixedStepWorkProfile& profile,
		PhysicsBackendExtraction& extraction,
		PhysicsBackendExtractionToken& token) const {
		if(!profile.world.IsValid() || profile.tick == 0U
			|| profile.fields == PhysicsBodyStateFieldMask::None || profile.rangeSize == 0U) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument,
				"The fixed-step extraction profile is invalid.");
		}

		PhysicsBackendExtractionRequest request;
		std::vector<std::uint32_t> selectedIndices;
		std::unique_lock lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded() || impl->physicsSystem == nullptr
			|| !HandleMatchesWorld(profile.world, impl->worldConfiguration.world)
			|| (profile.providerOrderGeneration != 0U
				&& profile.providerOrderGeneration != impl->bodyOrderGeneration)) {
			return Rejected(PhysicsBackendErrorCode::StaleWorld,
				"The extraction profile no longer matches the current provider order.");
		}
		selectedIndices = profile.activeStableIndices;
		selectedIndices.insert(selectedIndices.end(), profile.dirtyStableIndices.begin(), profile.dirtyStableIndices.end());
		// Jolt exposes its active membership directly. Combining that compact list
		// with the provider's dirty-key index removes the former whole-world scan
		// while retaining sleeping/static changes and caller-required bodies.
		impl->physicsSystem->GetActiveBodies(JPH::EBodyType::RigidBody, impl->activeBodiesScratch);
		for(const JPH::BodyID bodyId : impl->activeBodiesScratch) {
			if(const Impl::BodyRecord* body = impl->FindBodyByJoltId(bodyId); body != nullptr) {
				if(const auto found = impl->bodyOrderIndices.find(HandleKey(body->handle));
					found != impl->bodyOrderIndices.end()) selectedIndices.push_back(found->second);
			}
		}
		for(const std::uint64_t bodyKey : impl->dirtyBodyKeys) {
			if(const auto found = impl->bodyOrderIndices.find(bodyKey);
				found != impl->bodyOrderIndices.end()) selectedIndices.push_back(found->second);
		}
		for(const PhysicsBodyHandle handle : profile.explicitRequiredHandles) {
			if(const auto found = impl->bodyOrderIndices.find(HandleKey(handle));
				HandleMatchesWorld(handle, impl->worldConfiguration.world)
				&& found != impl->bodyOrderIndices.end()) {
				selectedIndices.push_back(found->second);
			}
		}
		std::sort(selectedIndices.begin(), selectedIndices.end());
		selectedIndices.erase(std::unique(selectedIndices.begin(), selectedIndices.end()), selectedIndices.end());
		if(std::any_of(selectedIndices.begin(), selectedIndices.end(),
			[this](std::uint32_t index) { return index >= impl->bodyOrder.size(); })) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument,
				"The extraction profile contains an out-of-range stable index.");
		}

		request.world = profile.world;
		request.tick = profile.tick;
		// ActiveBodies has the same non-consuming retained-state behavior needed by
		// a lease; the prepared stable span below is the actual authoritative selection.
		request.selection = PhysicsBackendExtractionSelection::ActiveBodies;
		request.fields = profile.fields;
		request.batchSize = profile.rangeSize;
		request.parallelThreshold = std::max<std::uint32_t>(1U, profile.rangeSize);
		// The retryable lease copies pending events below and erases them only after
		// acknowledgement. The nested body read must not consume that queue first.
		request.drainEvents = false;
		const PhysicsBackendResult extracted = ExtractLocked(
			request, extraction, selectedIndices, true, true);
		if(!extracted.Succeeded()) return extracted;
		std::uint64_t value = impl->nextExtractionToken++;
		if(value == 0U) value = impl->nextExtractionToken++;
		token = {profile.world, profile.tick, value};
		Impl::PendingExtractionLease lease;
		lease.token = token;
		lease.includesRemovedBodies = true;
		lease.includesEvents = HasPhysicsBodyStateFields(profile.fields, PhysicsBodyStateFieldMask::Events);
		lease.removedBodyCount = impl->pendingRemovedBodies.size();
		lease.eventCount = lease.includesEvents ? impl->pendingEvents.size() : 0U;
		for(const std::uint32_t index : selectedIndices) lease.bodyKeys.push_back(impl->bodyOrder[index]);
		extraction.removedBodies = impl->pendingRemovedBodies;
		if(lease.includesEvents) {
			extraction.events = impl->pendingEvents;
			extraction.droppedEventCount = impl->droppedEvents;
			extraction.eventDrainPerformed = true;
		}
		extraction.fullState = profile.fullStateReason != PhysicsBackendFullStateReason::None;
		extraction.providerOrderGeneration = impl->bodyOrderGeneration;
		extraction.totalBodyCount = impl->bodyOrder.size();
		extraction.examinedBodyCount = selectedIndices.size();
		impl->extractionLeases.emplace(value, std::move(lease));
		return Success("Jolt state was prepared in a retryable generation-bound extraction lease.");
	}

	PhysicsBackendResult JoltPhysicsBackend::AcknowledgeExtraction(PhysicsBackendExtractionToken token) {
		std::unique_lock lock(impl->mutex);
		const auto found = impl->extractionLeases.find(token.value);
		if(!token.IsValid() || found == impl->extractionLeases.end() || found->second.token.world != token.world
			|| found->second.token.tick != token.tick) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The extraction lease is stale or already resolved.");
		}
		for(const std::uint64_t key : found->second.bodyKeys) {
			if(const auto body = impl->bodies.find(key); body != impl->bodies.end()) {
				body->second.pendingChange = PhysicsBodyStateChangeMask::None;
				impl->dirtyBodyKeys.erase(key);
			}
		}
		if(found->second.includesRemovedBodies) {
			impl->pendingRemovedBodies.erase(impl->pendingRemovedBodies.begin(),
				impl->pendingRemovedBodies.begin() + std::min(found->second.removedBodyCount, impl->pendingRemovedBodies.size()));
		}
		if(found->second.includesEvents) {
			impl->pendingEvents.erase(impl->pendingEvents.begin(),
				impl->pendingEvents.begin() + std::min(found->second.eventCount, impl->pendingEvents.size()));
			if(impl->pendingEvents.empty()) impl->droppedEvents = 0U;
			impl->lastEventDrainTick = token.tick;
		}
		impl->extractionLeases.erase(found);
		return Success("The extraction lease was acknowledged after protected publication.");
	}

	PhysicsBackendResult JoltPhysicsBackend::AbortExtraction(PhysicsBackendExtractionToken token) {
		std::unique_lock lock(impl->mutex);
		const auto found = impl->extractionLeases.find(token.value);
		if(!token.IsValid() || found == impl->extractionLeases.end() || found->second.token.world != token.world
			|| found->second.token.tick != token.tick) {
			return Rejected(PhysicsBackendErrorCode::StaleHandle, "The extraction lease is stale or already resolved.");
		}
		// No provider-owned pending state changed while this token was prepared.
		impl->extractionLeases.erase(found);
		return Success("The extraction lease was aborted and remains available for retry.");
	}

	PhysicsBackendExtractionCapabilities JoltPhysicsBackend::ExtractionCapabilities() const noexcept {
		return {true, true, true, true, 8192U};
	}

	PhysicsBackendResult JoltPhysicsBackend::Extract(
		const PhysicsBackendExtractionRequest& request,
		PhysicsBackendExtraction& extraction) const {
		return ExtractLocked(request, extraction, {}, false, false);
	}

	PhysicsBackendResult JoltPhysicsBackend::ExtractLocked(
		const PhysicsBackendExtractionRequest& request,
		PhysicsBackendExtraction& extraction,
		std::span<const std::uint32_t> preparedStableIndices,
		bool usePreparedSelection,
		bool membershipLockHeld) const {
		// Retained states and event ownership are updated by this operation, so the
		// backend takes exclusive membership ownership. Independent Jolt getter calls
		// still run through bounded worker lanes while membership remains immutable.
		std::unique_lock lock(impl->mutex, std::defer_lock);
		if(!membershipLockHeld) lock.lock();
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(!request.IsValid() || impl->physicsSystem == nullptr
			|| !HandleMatchesWorld(request.world, impl->worldConfiguration.world)) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument,
				"Extraction targets an invalid request or stale Jolt world.");
		}

		extraction = {};
		extraction.world = request.world;
		extraction.tick = request.tick;
		extraction.providerOrderGeneration = impl->bodyOrderGeneration;
		extraction.totalBodyCount = impl->bodyOrder.size();
		extraction.extractedFields = request.fields;
		extraction.fullState = request.fullState;
		const JPH::BodyInterface& bodies = impl->physicsSystem->GetBodyInterface();
		std::vector<std::uint32_t> selectedIndices;
		if(usePreparedSelection) selectedIndices.assign(
			preparedStableIndices.begin(), preparedStableIndices.end());

		auto appendStableRange = [&](PhysicsBackendStableRange range) -> bool {
			if(range.EndIndex() > impl->bodyOrder.size()) return false;
			for(std::uint64_t index = range.firstIndex; index < range.EndIndex(); ++index) {
				selectedIndices.push_back(static_cast<std::uint32_t>(index));
			}
			return true;
		};

		if(!usePreparedSelection) switch(request.selection) {
		case PhysicsBackendExtractionSelection::FullState:
			selectedIndices.resize(impl->bodyOrder.size());
			std::iota(selectedIndices.begin(), selectedIndices.end(), 0U);
			extraction.examinedBodyCount = impl->bodyOrder.size();
			break;
		case PhysicsBackendExtractionSelection::StableRanges:
			for(const PhysicsBackendStableRange range : request.stableRanges) {
				if(!appendStableRange(range)) {
					return Rejected(PhysicsBackendErrorCode::InvalidArgument,
						"A requested stable range exceeds the current provider order.");
				}
			}
			extraction.examinedBodyCount = selectedIndices.size();
			break;
		case PhysicsBackendExtractionSelection::ExplicitHandles:
			for(const PhysicsBodyHandle handle : request.explicitHandles) {
				if(!HandleMatchesWorld(handle, impl->worldConfiguration.world)) continue;
				const auto found = impl->bodyOrderIndices.find(HandleKey(handle));
				if(found != impl->bodyOrderIndices.end()) selectedIndices.push_back(found->second);
			}
			extraction.examinedBodyCount = request.explicitHandles.size();
			break;
		case PhysicsBackendExtractionSelection::ActiveBodies:
		case PhysicsBackendExtractionSelection::PublicationRelevant:
			impl->physicsSystem->GetActiveBodies(JPH::EBodyType::RigidBody, impl->activeBodiesScratch);
			for(const JPH::BodyID bodyId : impl->activeBodiesScratch) {
				if(const Impl::BodyRecord* body = impl->FindBodyByJoltId(bodyId); body != nullptr) {
					if(const auto found = impl->bodyOrderIndices.find(HandleKey(body->handle));
						found != impl->bodyOrderIndices.end()) selectedIndices.push_back(found->second);
				}
			}
			if(request.selection == PhysicsBackendExtractionSelection::PublicationRelevant) {
				for(const std::uint64_t bodyKey : impl->dirtyBodyKeys) {
					if(const auto found = impl->bodyOrderIndices.find(bodyKey);
						found != impl->bodyOrderIndices.end()) selectedIndices.push_back(found->second);
				}
			}
			// Explicit consumers such as ragdolls need sleeping mapped bodies, but
			// they must join the incremental active/dirty selection rather than force a
			// provider-wide state read. The stable lookup keeps this addition bounded.
			for(const PhysicsBodyHandle handle : request.explicitHandles) {
				if(!HandleMatchesWorld(handle, impl->worldConfiguration.world)) continue;
				const auto found = impl->bodyOrderIndices.find(HandleKey(handle));
				if(found != impl->bodyOrderIndices.end()) selectedIndices.push_back(found->second);
			}
			break;
		}
		if(!usePreparedSelection) {
			std::sort(selectedIndices.begin(), selectedIndices.end());
			selectedIndices.erase(std::unique(selectedIndices.begin(), selectedIndices.end()), selectedIndices.end());
		}
		extraction.examinedBodyCount = selectedIndices.size();
		struct ExtractionRecordSnapshot {
			std::uint32_t stableIndex = 0U;
			PhysicsBodyHandle handle;
			TerraEngine::UUID objectId{};
			PhysicsGeneration objectGeneration = 0U;
			PhysicsGeneration componentGeneration = 0U;
			JPH::BodyID bodyId;
			PhysicsBodyStateChangeMask pendingChange = PhysicsBodyStateChangeMask::None;
			PhysicsMotionType motionType = PhysicsMotionType::Static;
			float mass = 0.0F;
			std::uint32_t contactCount = 0U;
			bool retainedAwake = false;
		};
		std::vector<ExtractionRecordSnapshot> immutableRecords;
		immutableRecords.reserve(selectedIndices.size());
		for(const std::uint32_t stableIndex : selectedIndices) {
			auto found = impl->bodies.find(impl->bodyOrder[stableIndex]);
			if(found == impl->bodies.end()) {
				return ProviderFailure("Stable Jolt body order changed while preparing extraction records.");
			}
			const Impl::BodyRecord& record = found->second;
			immutableRecords.push_back({stableIndex, record.handle, record.objectId,
				record.objectGeneration, record.componentGeneration, record.bodyId,
				record.pendingChange, record.motionType, record.mass,
				record.retainedState.contactCount, record.retainedState.awake});
		}
		extraction.bodies.resize(immutableRecords.size());
		if(request.selection == PhysicsBackendExtractionSelection::PublicationRelevant
			|| request.selection == PhysicsBackendExtractionSelection::FullState) {
			extraction.removedBodies = std::move(impl->pendingRemovedBodies);
			impl->pendingRemovedBodies.clear();
		}

		const auto readRange = [&](std::size_t begin, std::size_t end) {
			for(std::size_t outputIndex = begin; outputIndex < end; ++outputIndex) {
				// Worker ranges receive only copied metadata plus provider getter access.
				// Retained-state, pending-change, and event ownership is committed below
				// after every range joins under this protected provider boundary.
				const ExtractionRecordSnapshot& record = immutableRecords[outputIndex];
				PhysicsBackendBodyState state;
				state.handle = record.handle;
				state.stableIndex = record.stableIndex;
				state.objectId = record.objectId;
				state.objectGeneration = record.objectGeneration;
				state.componentGeneration = record.componentGeneration;
				state.fields = static_cast<PhysicsBodyStateFieldMask>(
					static_cast<std::uint32_t>(request.fields)
					& static_cast<std::uint32_t>(PhysicsBodyStateFieldMask::BodyState));
				state.change = record.pendingChange;
				state.motionType = record.motionType;
				if(request.selection == PhysicsBackendExtractionSelection::ExplicitHandles) {
					state.change |= PhysicsBodyStateChangeMask::ExplicitlyRequested;
				}

				if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::Pose)) {
					JPH::RVec3 position;
					JPH::Quat rotation;
					bodies.GetPositionAndRotation(record.bodyId, position, rotation);
					state.pose = {FromJoltPosition(position), FromJoltRotation(rotation)};
				}
				if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::LinearVelocity)
					|| HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::AngularVelocity)) {
					JPH::Vec3 linearVelocity;
					JPH::Vec3 angularVelocity;
					bodies.GetLinearAndAngularVelocity(record.bodyId, linearVelocity, angularVelocity);
					if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::LinearVelocity)) {
						state.linearVelocity = FromJoltVector(linearVelocity);
					}
					if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::AngularVelocity)) {
						state.angularVelocity = FromJoltVector(angularVelocity);
					}
				}
				if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::Mass)) {
					state.mass = record.mass;
				}
				if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::ContactCount)) {
					state.contactCount = record.contactCount;
				}
				if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::Awake)) {
					state.awake = bodies.IsActive(record.bodyId);
					if(state.awake != record.retainedAwake) {
						state.change |= state.awake
							? PhysicsBodyStateChangeMask::Awakened
							: PhysicsBodyStateChangeMask::Slept;
					}
				}
				extraction.bodies[outputIndex] = state;
			}
		};

		// The adapter owns the safety fallback: one worker, a small selection,
		// disabled provider capability, or an explicit request all execute the same
		// immutable reader inline. Only the range reads parallelize; provider event
		// draining and retained-state acknowledgement remain protected below.
		const PhysicsIndependentRangeExecution execution = impl->jobAdapter->ExecuteIndependentRanges(
			selectedIndices.size(), request.batchSize, request.parallelThreshold,
			request.allowParallelReads && ExtractionCapabilities().independentBodyReadsSafe,
			readRange);
		if(!execution.succeeded) {
			extraction.bodies.clear();
			return ProviderFailure("A bounded Jolt extraction range failed.");
		}
		for(std::size_t index = 0U; index < immutableRecords.size(); ++index) {
			const ExtractionRecordSnapshot& source = immutableRecords[index];
			auto found = impl->bodies.find(impl->bodyOrder[source.stableIndex]);
			if(found == impl->bodies.end() || found->second.handle != source.handle) {
				extraction.bodies.clear();
				return ProviderFailure("Provider membership changed before extraction state could commit.");
			}
			Impl::BodyRecord& retained = found->second;
			const PhysicsBackendBodyState& state = extraction.bodies[index];
			if(HasPhysicsBodyStateFields(state.fields, PhysicsBodyStateFieldMask::Pose)) retained.retainedState.pose = state.pose;
			if(HasPhysicsBodyStateFields(state.fields, PhysicsBodyStateFieldMask::LinearVelocity)) retained.retainedState.linearVelocity = state.linearVelocity;
			if(HasPhysicsBodyStateFields(state.fields, PhysicsBodyStateFieldMask::AngularVelocity)) retained.retainedState.angularVelocity = state.angularVelocity;
			if(HasPhysicsBodyStateFields(state.fields, PhysicsBodyStateFieldMask::Awake)) retained.retainedState.awake = state.awake;
			retained.retainedState.fields |= state.fields;
			retained.retainedState.change = state.change;
			if(request.selection == PhysicsBackendExtractionSelection::PublicationRelevant
				|| request.selection == PhysicsBackendExtractionSelection::FullState) {
				retained.pendingChange = PhysicsBodyStateChangeMask::None;
				impl->dirtyBodyKeys.erase(HandleKey(retained.handle));
			}
		}
		extraction.extractedBodyCount = extraction.bodies.size();
		extraction.extractionRangeCount = execution.rangeCount;
		extraction.usedParallelReads = execution.parallel;
		extraction.usedSerialFallback = execution.serialFallback;
		extraction.activeBodyCount = static_cast<std::uint64_t>(
			impl->physicsSystem->GetNumActiveBodies(JPH::EBodyType::RigidBody));
		extraction.contactCount = static_cast<std::uint64_t>(std::count_if(
			impl->pendingEvents.begin(), impl->pendingEvents.end(), [](const PhysicsEvent& event) {
				return event.type == PhysicsEventType::Contact;
			}));

		if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::Constraints)) {
			extraction.constraints.reserve(impl->constraintOrder.size());
			for(const std::uint64_t key : impl->constraintOrder) {
				const auto found = impl->constraints.find(key);
				if(found == impl->constraints.end()) continue;
				const Impl::ConstraintRecord& record = found->second;
				if(!record.added || record.constraint == nullptr) continue;
				PhysicsBackendConstraintState state;
				state.handle = record.handle; state.ownerObjectId = record.ownerObjectId;
				state.ownerObjectGeneration = record.ownerObjectGeneration; state.componentGeneration = record.componentGeneration;
				state.recordId = record.recordId; state.recordGeneration = record.recordGeneration; state.enabled = record.enabled;
				switch(record.kind) {
				case PhysicsConstraintKind::Fixed: {
					const auto& value = static_cast<const JPH::FixedConstraint&>(*record.constraint);
					state.linearImpulseMagnitude = Magnitude(value.GetTotalLambdaPosition()); state.angularImpulseMagnitude = Magnitude(value.GetTotalLambdaRotation()); break;
				}
				case PhysicsConstraintKind::Point: state.linearImpulseMagnitude = Magnitude(static_cast<const JPH::PointConstraint&>(*record.constraint).GetTotalLambdaPosition()); break;
				case PhysicsConstraintKind::Distance: state.linearImpulseMagnitude = std::abs(static_cast<const JPH::DistanceConstraint&>(*record.constraint).GetTotalLambdaPosition()); break;
				case PhysicsConstraintKind::Hinge: {
					const auto& value = static_cast<const JPH::HingeConstraint&>(*record.constraint);
					state.linearImpulseMagnitude = Magnitude(value.GetTotalLambdaPosition()); state.angularImpulseMagnitude = Magnitude(value.GetTotalLambdaRotation()) + std::abs(value.GetTotalLambdaRotationLimits()) + std::abs(value.GetTotalLambdaMotor()); break;
				}
				case PhysicsConstraintKind::Slider: {
					const auto& value = static_cast<const JPH::SliderConstraint&>(*record.constraint);
					state.linearImpulseMagnitude = Magnitude(value.GetTotalLambdaPosition()) + std::abs(value.GetTotalLambdaPositionLimits()) + std::abs(value.GetTotalLambdaMotor()); state.angularImpulseMagnitude = Magnitude(value.GetTotalLambdaRotation()); break;
				}
				case PhysicsConstraintKind::Cone: {
					const auto& value = static_cast<const JPH::ConeConstraint&>(*record.constraint);
					state.linearImpulseMagnitude = Magnitude(value.GetTotalLambdaPosition()); state.angularImpulseMagnitude = std::abs(value.GetTotalLambdaRotation()); break;
				}
				case PhysicsConstraintKind::SwingTwist: {
					const auto& value = static_cast<const JPH::SwingTwistConstraint&>(*record.constraint);
					state.linearImpulseMagnitude = Magnitude(value.GetTotalLambdaPosition()); state.angularImpulseMagnitude = std::abs(value.GetTotalLambdaTwist()) + std::abs(value.GetTotalLambdaSwingY()) + std::abs(value.GetTotalLambdaSwingZ()) + Magnitude(value.GetTotalLambdaMotor()); break;
				}
				case PhysicsConstraintKind::SixDegreesOfFreedom: {
					const auto& value = static_cast<const JPH::SixDOFConstraint&>(*record.constraint);
					state.linearImpulseMagnitude = Magnitude(value.GetTotalLambdaPosition()) + Magnitude(value.GetTotalLambdaMotorTranslation()); state.angularImpulseMagnitude = Magnitude(value.GetTotalLambdaRotation()) + Magnitude(value.GetTotalLambdaMotorRotation()); break;
				}
				case PhysicsConstraintKind::Gear: state.angularImpulseMagnitude = std::abs(static_cast<const JPH::GearConstraint&>(*record.constraint).GetTotalLambda()); break;
				}
				extraction.constraints.push_back(state);
			}
		}

		if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::Characters)) {
			extraction.characters.reserve(impl->characterOrder.size());
			for(const std::uint64_t key : impl->characterOrder) {
				const auto found = impl->characters.find(key);
				if(found == impl->characters.end()) continue;
				const Impl::CharacterRecord& record = found->second;
				if(!record.committed || record.character == nullptr) continue;
				const JPH::CharacterVirtual& character = *record.character;
				PhysicsBackendCharacterState state;
				state.handle = record.handle; state.objectId = record.objectId; state.objectGeneration = record.objectGeneration; state.componentGeneration = record.componentGeneration;
				state.pose = {FromJoltPosition(character.GetPosition()), FromJoltRotation(character.GetRotation())}; state.linearVelocity = FromJoltVector(character.GetLinearVelocity());
				state.groundPosition = FromJoltPosition(character.GetGroundPosition()); state.groundNormal = FromJoltVector(character.GetGroundNormal()); state.supportVelocity = FromJoltVector(character.GetGroundVelocity()); state.supported = character.IsSupported();
				switch(character.GetGroundState()) {
				case JPH::CharacterBase::EGroundState::OnGround: state.groundState = PhysicsCharacterGroundState::OnGround; break;
				case JPH::CharacterBase::EGroundState::OnSteepGround: state.groundState = PhysicsCharacterGroundState::OnSteepGround; break;
				case JPH::CharacterBase::EGroundState::NotSupported: state.groundState = PhysicsCharacterGroundState::NotSupported; break;
				case JPH::CharacterBase::EGroundState::InAir: state.groundState = PhysicsCharacterGroundState::InAir; break;
				}
				if(const Impl::BodyRecord* support = impl->FindBodyByJoltId(character.GetGroundBodyID())) state.supportBody = support->handle;
				state.contactCount = static_cast<std::uint32_t>(std::count_if(character.GetActiveContacts().begin(), character.GetActiveContacts().end(), [](const JPH::CharacterContact& contact) { return contact.mHadCollision; }));
				state.completedStepDuration = record.completedStepDuration;
			state.requestedPlanarVelocity = record.requestedPlanarVelocity;
			state.realizedDisplacement = record.realizedDisplacement;
			state.requestedYawRadians = record.requestedYawRadians;
			state.realizedYawRadians = record.realizedYawRadians;
				state.motionDiscontinuity = record.motionDiscontinuity;
				extraction.characters.push_back(state);
			}
		}
		extraction.constraintCount = extraction.constraints.size();

		if(HasPhysicsBodyStateFields(request.fields, PhysicsBodyStateFieldMask::Events)
			&& request.drainEvents && (request.tick == 0U || request.tick > impl->lastEventDrainTick)) {
			extraction.events = std::move(impl->pendingEvents);
			impl->pendingEvents.clear();
			extraction.droppedEventCount = impl->droppedEvents;
			impl->droppedEvents = 0U;
			impl->lastEventDrainTick = request.tick;
			extraction.eventDrainPerformed = true;
		}
		return Success("Jolt state was collected through deterministic bounded provider ranges.");
	}

	PhysicsBackendResult JoltPhysicsBackend::CommitStaging(PhysicsBackendStagingToken staging) {
		std::lock_guard lock(impl->mutex);
		const PhysicsBackendResult ready = impl->CheckReady();
		if(!ready.Succeeded()) return ready;
		if(impl->physicsSystem == nullptr || !HandleMatchesWorld(staging.world, impl->worldConfiguration.world)) {
			return Rejected(PhysicsBackendErrorCode::StaleWorld, "The staging token targets a stale world.");
		}
		auto record = impl->staging.find(staging.value);
		if(record == impl->staging.end()) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The staging token was not found.");
		}
		// Do not expose any staged record once the provider has entered a contained
		// failure state. Keeping the staging record intact lets the caller execute
		// the normal inverse path without touching the last known-good world.
		if(!impl->CheckProviderHealth()) {
			return ProviderFailure("Jolt was unhealthy before staging publication.", true);
		}
		auto& bodyInterface = impl->physicsSystem->GetBodyInterface();
		if(!record->second.constraintKeys.empty()) {
			// A constraint added after packet staging deliberately cancels background
			// preparation. Its solver-visible insertion order remains the established
			// sequential authored order below.
			impl->AbortPreparedActivationPartitions(record->second);
			// Constraint solvers are sensitive to broadphase/body insertion order.
			// Preserve the established one-at-a-time order for dependent admissions;
			// unconstrained bulk scenes still use Jolt's faster prepared partitions.
			for(std::uint64_t bodyKey : record->second.bodyKeys) {
				auto body = impl->bodies.find(bodyKey);
				if(body == impl->bodies.end() || body->second.added || !body->second.enabled) continue;
				bodyInterface.AddBody(body->second.bodyId,
					body->second.startAwake && body->second.motionType != PhysicsMotionType::Static
						? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
			}
		} else if(!record->second.preparedActivationPartitions.empty()) {
			// CreateBodies already performed the documented background-safe prepare
			// work while its caller lane built engine records. Finalize consumes those
			// same (possibly shuffled) private ID arrays without another provider pass.
			for(auto& partition : record->second.preparedActivationPartitions) {
				if(!partition.prepared || partition.bodyIds.empty()) continue;
				bodyInterface.AddBodiesFinalize(partition.bodyIds.data(),
					static_cast<int>(partition.bodyIds.size()), partition.addState, partition.activation);
				partition.prepared = false;
			}
			record->second.preparedActivationPartitions.clear();
		} else {
			struct ActivationPartition {
				JPH::EActivation activation = JPH::EActivation::DontActivate;
				std::vector<JPH::BodyID> bodies;
			};
			std::vector<ActivationPartition> activationPartitions;
			activationPartitions.reserve(2U);
			for(std::uint64_t bodyKey : record->second.bodyKeys) {
				auto body = impl->bodies.find(bodyKey);
				if(body == impl->bodies.end() || body->second.added || !body->second.enabled) continue;
				const bool activate = body->second.startAwake
					&& body->second.motionType != PhysicsMotionType::Static;
				const JPH::EActivation activation = activate
					? JPH::EActivation::Activate : JPH::EActivation::DontActivate;
				// Keep contiguous activation runs in authored order. Reordering every
				// dormant body ahead of every active body changes Jolt's broadphase insertion
				// order and can change deterministic constrained poses even though the set of
				// admitted bodies is identical.
				if(activationPartitions.empty() || activationPartitions.back().activation != activation) {
					activationPartitions.push_back({activation, {}});
				}
				activationPartitions.back().bodies.push_back(body->second.bodyId);
			}
			const auto finalizePartition = [&bodyInterface](ActivationPartition& partition) -> bool {
				std::vector<JPH::BodyID>& bodies = partition.bodies;
				if(bodies.empty()) return true;
				if(bodies.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
					return false;
				}
				// Jolt may reorder the copied IDs during preparation. No engine identity
				// table observes that temporary provider order; visibility begins only
				// after the entire staging record commits below.
				const int count = static_cast<int>(bodies.size());
				const JPH::BodyInterface::AddState addState = bodyInterface.AddBodiesPrepare(bodies.data(), count);
				bodyInterface.AddBodiesFinalize(bodies.data(), count, addState, partition.activation);
				return true;
			};
			for(ActivationPartition& partition : activationPartitions) {
				if(!finalizePartition(partition)) {
					return Rejected(PhysicsBackendErrorCode::CapacityExceeded,
						"The provider admission batch exceeds Jolt's bounded bulk-add range.");
				}
			}
		}
		for(std::uint64_t bodyKey : record->second.bodyKeys) {
			auto body = impl->bodies.find(bodyKey);
			if(body != impl->bodies.end() && body->second.enabled) body->second.added = true;
		}
		for(std::uint64_t constraintKey : record->second.constraintKeys) {
			auto constraint = impl->constraints.find(constraintKey);
			if(constraint != impl->constraints.end()) {
				if(constraint->second.enabled) {
					impl->physicsSystem->AddConstraint(constraint->second.constraint);
					constraint->second.added = true;
				}
			}
		}
		for(std::uint64_t characterKey : record->second.characterKeys) {
			auto character = impl->characters.find(characterKey);
			if(character != impl->characters.end()) {
				character->second.committed = true;
			}
		}

		if(!impl->CheckProviderHealth()) {
			// Jolt publication operations are void, so assertions and allocation
			// diagnostics are the only late failure channel. Reverse visibility in
			// strict dependency order and leave token ownership unchanged; the caller
			// can then invoke RollbackStaging to destroy every provider record.
			for(auto constraintKey = record->second.constraintKeys.rbegin();
				constraintKey != record->second.constraintKeys.rend(); ++constraintKey) {
				auto constraint = impl->constraints.find(*constraintKey);
				if(constraint != impl->constraints.end() && constraint->second.added) {
					impl->physicsSystem->RemoveConstraint(constraint->second.constraint);
					constraint->second.added = false;
				}
			}
			for(auto characterKey = record->second.characterKeys.rbegin();
				characterKey != record->second.characterKeys.rend(); ++characterKey) {
				auto character = impl->characters.find(*characterKey);
				if(character != impl->characters.end()) character->second.committed = false;
			}
			for(auto bodyKey = record->second.bodyKeys.rbegin();
				bodyKey != record->second.bodyKeys.rend(); ++bodyKey) {
				auto body = impl->bodies.find(*bodyKey);
				if(body != impl->bodies.end() && body->second.added) {
					impl->physicsSystem->GetBodyInterface().RemoveBody(body->second.bodyId);
					body->second.added = false;
				}
			}
			return ProviderFailure("Jolt reported a fatal failure while committing staging.", true);
		}

		// Publication is now known-good. Only this point changes object lookup and
		// clears staging ownership, so staged replacements never hide the live body
		// before the transaction has succeeded as a whole.
		for(std::uint64_t bodyKey : record->second.bodyKeys) {
			auto body = impl->bodies.find(bodyKey);
			if(body == impl->bodies.end()) continue;
			body->second.stagingToken = 0U;
			impl->bodyObjectToKey[body->second.objectId] = bodyKey;
			impl->dirtyBodyKeys.insert(bodyKey);
		}
		if(!record->second.bodyKeys.empty()) impl->RebuildBodyOrder();
		for(std::uint64_t constraintKey : record->second.constraintKeys) {
			auto constraint = impl->constraints.find(constraintKey);
			if(constraint != impl->constraints.end()) constraint->second.stagingToken = 0U;
		}
		if(!record->second.constraintKeys.empty()) impl->RebuildConstraintOrder();
		for(std::uint64_t characterKey : record->second.characterKeys) {
			auto character = impl->characters.find(characterKey);
			if(character != impl->characters.end()) {
				character->second.stagingToken = 0U;
				if(character->second.committed && character->second.character != nullptr) {
					impl->characterCollisions.Add(character->second.character.get(),
						character->second.settings.collisionLayer, character->second.settings.collisionMask);
				}
			}
		}
		if(!record->second.characterKeys.empty()) impl->RebuildCharacterOrder();
		for(std::uint64_t shapeKey : record->second.shapeKeys) {
			auto shape = impl->shapes.find(shapeKey);
			if(shape != impl->shapes.end()) shape->second.stagingToken = 0U;
		}
		impl->staging.erase(record);
		return Success("The staged provider records are now visible.");
	}

	PhysicsBackendResult JoltPhysicsBackend::RollbackStaging(PhysicsBackendStagingToken staging) {
		std::lock_guard lock(impl->mutex);
		auto record = impl->staging.find(staging.value);
		if(record == impl->staging.end() || record->second.world != staging.world) {
			return Rejected(PhysicsBackendErrorCode::InvalidArgument, "The staging token was not found.");
		}
		// Jolt requires every background AddBodiesPrepare handle to be consumed by a
		// matching finalize or abort call before its uncommitted body IDs are freed.
		impl->AbortPreparedActivationPartitions(record->second);
		for(auto constraintKey = record->second.constraintKeys.rbegin(); constraintKey != record->second.constraintKeys.rend(); ++constraintKey) {
			auto constraint = impl->constraints.find(*constraintKey);
			if(constraint != impl->constraints.end()) {
				if(constraint->second.added) impl->physicsSystem->RemoveConstraint(constraint->second.constraint);
				impl->constraints.erase(constraint);
			}
		}
		for(auto characterKey = record->second.characterKeys.rbegin(); characterKey != record->second.characterKeys.rend(); ++characterKey) {
			auto character = impl->characters.find(*characterKey);
			if(character != impl->characters.end()) {
				impl->characterCollisions.Remove(character->second.character.get());
				impl->characters.erase(character);
			}
		}
		for(auto bodyKey = record->second.bodyKeys.rbegin(); bodyKey != record->second.bodyKeys.rend(); ++bodyKey) {
			auto body = impl->bodies.find(*bodyKey);
			if(body != impl->bodies.end()) {
				if(body->second.added) impl->physicsSystem->GetBodyInterface().RemoveBody(body->second.bodyId);
				impl->physicsSystem->GetBodyInterface().DestroyBody(body->second.bodyId);
				impl->bodyIdToKey.erase(body->second.bodyId.GetIndexAndSequenceNumber());
				if(const auto indexed = impl->bodyObjectToKey.find(body->second.objectId);
					indexed != impl->bodyObjectToKey.end() && indexed->second == *bodyKey) {
					impl->bodyObjectToKey.erase(indexed);
				}
				impl->dirtyBodyKeys.erase(*bodyKey);
				impl->bodies.erase(body);
			}
		}
		for(auto shapeKey = record->second.shapeKeys.rbegin(); shapeKey != record->second.shapeKeys.rend(); ++shapeKey) {
			impl->shapes.erase(*shapeKey);
		}
		impl->staging.erase(record);
		return Success("The staged provider records were completely discarded.");
	}

	bool JoltPhysicsBackend::IsHealthy() const noexcept {
		return impl->CheckProviderHealth();
	}

	PhysicsAllocationDiagnostics JoltPhysicsBackend::AllocationDiagnostics() const noexcept {
		return impl->allocator != nullptr ? impl->allocator->Diagnostics() : PhysicsAllocationDiagnostics{};
	}

	PhysicsBackendJobDrainDiagnostics JoltPhysicsBackend::JobDiagnostics() const noexcept {
		const PhysicsBackendJobTelemetry diagnostics = JobTelemetry();
		return {diagnostics.queued, diagnostics.activePumps};
	}

	PhysicsBackendJobTelemetry JoltPhysicsBackend::JobTelemetry() const noexcept {
		if(impl->jobAdapter == nullptr) return {};
		const PhysicsJobAdapterDiagnostics source = impl->jobAdapter->Diagnostics();
		PhysicsBackendJobTelemetry result;
		result.submitted = source.submitted;
		result.completed = source.completed;
		result.rejected = source.rejected;
		result.batchCount = source.batchCount;
		result.lockAcquisitionCount = source.lockAcquisitionCount;
		result.pumpSubmissionCount = source.pumpSubmissionCount;
		result.barrierWaitCount = source.barrierWaitCount;
		result.barrierWaitMicroseconds = source.barrierWaitMicroseconds;
		result.maximumBarrierWaitMicroseconds = source.maximumBarrierWaitMicroseconds;
		result.jobExecutionMicroseconds = source.jobExecutionMicroseconds;
		result.queued = source.queued;
		result.activePumps = source.activePumps;
		result.maximumActivePumps = source.maxActivePumps;
		result.workerLimit = source.workerLimit;
		result.observedWorkerThreads = source.observedWorkerThreads;
		result.available = true;
		result.idle = source.queued == 0U && source.activePumps == 0U;
		return result;
	}

	PhysicsBackendSimulationQuality JoltPhysicsBackend::AppliedSimulationQuality() const noexcept {
		std::shared_lock lock(impl->mutex);
		PhysicsBackendSimulationQuality result;
		if(impl->physicsSystem == nullptr || !impl->worldConfiguration.world.IsValid()) return result;
		const JPH::PhysicsSettings& settings = impl->physicsSystem->GetPhysicsSettings();
		result.world = impl->worldConfiguration.world;
		result.velocityIterations = settings.mNumVelocitySteps;
		result.positionIterations = settings.mNumPositionSteps;
		result.applied = true;
		return result;
	}

	PhysicsProviderError JoltPhysicsBackend::LastProviderError() const {
		return impl->allocator != nullptr ? impl->allocator->LastError() : PhysicsProviderError{};
	}

	void JoltPhysicsBackend::ReportFatalProviderFailureForValidation() noexcept {
		std::lock_guard lock(impl->mutex);
		if(impl->allocator == nullptr) return;
		// Recording a translated failure keeps this validation representative of an
		// actual callback failure while avoiding undefined behavior from a real OOM.
		impl->allocator->ReportAllocationFailureForValidation(4096U);
		(void)impl->CheckProviderHealth();
	}
}
