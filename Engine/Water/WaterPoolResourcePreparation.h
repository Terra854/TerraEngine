// Protected-owner coordinator for detached CPU preparation. Poll never waits;
// worker tasks own copied values and never call WaterSystem or live scene APIs.
#pragma once
#include "Water/WaterDisturbance.h"
#include <memory>
#include <span>
class ThreadPool;
namespace TerraEngine::Water
{
	struct WaterPoolResourceKey
	{
		WaterPreparedBody body;
		WaterPoolDisturbanceControls controls;
		std::uint64_t epoch=0;
	};
	enum class WaterPoolPreparationStatus : std::uint8_t
	{ Missing,Pending,StalePending,Ready,Failed,Capacity,InvalidKey,ExecutorUnavailable };
	struct WaterPoolPreparationObservation
	{
		WaterPoolPreparationStatus status=WaterPoolPreparationStatus::Missing;
		std::uint64_t requestId=0;
		WaterRippleReason reason=WaterRippleReason::None;
		bool taskException=false;
	};
	struct WaterPoolPreparationReady
	{
		WaterPoolPreparationObservation observation;
		std::shared_ptr<const WaterPoolPreparedResources> resources;
	};
	struct WaterPoolPreparationLimits { std::size_t maximumPending=2,maximumReady=4; };
	class WaterPoolResourcePreparation
	{
	public:
		// Owner methods are serialized by the caller's protected scheduler path.
		// The executor must outlive admissions. Destruction itself never waits.
		TERRAENGINE_API explicit WaterPoolResourcePreparation(ThreadPool& executor,WaterPoolPreparationLimits limits={});
		TERRAENGINE_API ~WaterPoolResourcePreparation();
		WaterPoolResourcePreparation(const WaterPoolResourcePreparation&)=delete;
		WaterPoolResourcePreparation& operator=(const WaterPoolResourcePreparation&)=delete;
		[[nodiscard]] TERRAENGINE_API WaterPoolPreparationObservation Request(const WaterPoolResourceKey& key);
		// Only wait_for(0) then get() for an actually ready promise. Stale tasks
		// retain their storage/global slot until their real future has settled.
		TERRAENGINE_API void Poll();
		[[nodiscard]] TERRAENGINE_API WaterPoolPreparationObservation Read(const WaterPoolResourceKey& key) const;
		[[nodiscard]] TERRAENGINE_API WaterPoolPreparationReady TakeReady(const WaterPoolResourceKey& currentExactKey);
		// Cancelling interest never destroys pending storage or reopens its cap.
		TERRAENGINE_API void RetainOnly(std::span<const WaterPoolResourceKey> currentExactKeys);
		[[nodiscard]] TERRAENGINE_API std::size_t PendingCount() const noexcept;
		[[nodiscard]] TERRAENGINE_API std::size_t ReadyCount() const noexcept;
		[[nodiscard]] static TERRAENGINE_API std::size_t GlobalHeldWorkCount() noexcept;
	private:
		struct State;
		std::unique_ptr<State> state;
	};
}
