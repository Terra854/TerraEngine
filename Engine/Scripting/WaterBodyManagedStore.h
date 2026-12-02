// Engine-owned bounded authoring admission and immutable body snapshots.
#pragma once
#include "WaterBodyManagedEdits.h"
#include "WaterBodyManagedAbi.h"
#include "Scene/SceneMutationQueue.h"
#include <array>
#include <mutex>
namespace TerraEngine::Water::ManagedBody
{
	inline constexpr std::size_t kBodyRequestCapacity=256;
	struct BodyReceipt {std::uint64_t requestId=0;NativeWaterBodyRequestStatus status=NativeWaterBodyRequestStatus::Unavailable;std::size_t appliedWrites=0;std::array<char,256> detail{};};
	struct BodyPublication {std::uint64_t scene=0,play=0,frame=0;std::vector<std::shared_ptr<const AuthoringSnapshot>> bodies;};
	class TERRAENGINE_API BodyStore
	{
	public:
		void ActivateProtected(std::uint64_t authority) noexcept;
		void InvalidateProtected() noexcept;
		bool CaptureProtected(ObjectManager&,std::uint64_t authority,std::uint64_t frame,std::string& reason);
		std::shared_ptr<const AuthoringSnapshot> ReadSnapshot(std::uint32_t entity) const;
		std::shared_ptr<const AuthoringSnapshot> ReadSnapshot(UUID) const;
		std::shared_ptr<const AuthoringSnapshot> CurrentProtected(ObjectManager&,UUID,std::uint64_t authority) const;
		std::optional<BodyReceipt> Submit(std::string_view,std::string& reason);
		std::optional<BodyReceipt> Read(std::uint64_t) const;
		void DispatchProtected(ObjectManager&,Scene::SceneMutationQueue&,std::uint64_t authority);
	private:
		struct Slot;mutable std::mutex mutex;
		std::uint64_t activeAuthority=0;
		std::shared_ptr<const BodyPublication> publication;
		std::array<std::shared_ptr<Slot>,kBodyRequestCapacity> rows{};
		bool MatchesLocked(const AuthoringSnapshot&) const noexcept;
	};
	nlohmann::json EncodeBodyReceipt(const BodyReceipt&);
}
