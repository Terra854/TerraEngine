// Testing-only observation of real auxiliary Water GPU factories and owners.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
namespace TerraEngine::Renderer::Vulkan::WaterAuxActivity
{
	enum class PrepareKind : std::uint8_t { Staging,VisibleStaging,HistoryPipeline,HistoryFrame,EffectPipeline,EffectFrame,Count };
	enum class OwnerKind : std::uint8_t { Staging,HistoryPipeline,HistoryFrame,EffectPipeline,EffectFrame,Count };
	enum class RecordKind : std::uint8_t { OpaqueInputs,SurfaceBegin,SurfaceEnd,History,Effect,Count };
	struct Snapshot
	{
		std::array<std::uint64_t,static_cast<std::size_t>(PrepareKind::Count)> prepareCalls{};
		std::array<std::uint64_t,static_cast<std::size_t>(OwnerKind::Count)> liveOwners{};
		std::array<std::uint64_t,static_cast<std::size_t>(RecordKind::Count)> recordCalls{};
		std::uint64_t meshCommandsIssued=0,computeCommandsIssued=0,imageCopiesIssued=0;
	};
	namespace Detail
	{
		inline std::array<std::atomic<std::uint64_t>,static_cast<std::size_t>(PrepareKind::Count)> prepares{};
		inline std::array<std::atomic<std::uint64_t>,static_cast<std::size_t>(OwnerKind::Count)> owners{};
		inline std::array<std::atomic<std::uint64_t>,static_cast<std::size_t>(RecordKind::Count)> records{};
		inline std::atomic<std::uint64_t> meshes{},computes{},copies{};
	}
	// Attempts are observed before any native work, including failed or elided
	// factory calls. A positive attempt never establishes successful allocation.
	inline void Prepare(PrepareKind kind) noexcept {Detail::prepares[static_cast<std::size_t>(kind)].fetch_add(1,std::memory_order_relaxed);}
	inline void Record(RecordKind kind) noexcept {Detail::records[static_cast<std::size_t>(kind)].fetch_add(1,std::memory_order_relaxed);}
	inline void MeshCommand() noexcept {Detail::meshes.fetch_add(1,std::memory_order_relaxed);}
	inline void ComputeCommand() noexcept {Detail::computes.fetch_add(1,std::memory_order_relaxed);}
	inline void ImageCopy() noexcept {Detail::copies.fetch_add(1,std::memory_order_relaxed);}
	// This member observes the actual retained C++ owner through final teardown,
	// including partially prepared failure owners. It is not an allocation count.
	struct Owner
	{
		OwnerKind kind;
		explicit Owner(OwnerKind value) noexcept:kind(value){Detail::owners[static_cast<std::size_t>(kind)].fetch_add(1,std::memory_order_relaxed);}
		~Owner(){Detail::owners[static_cast<std::size_t>(kind)].fetch_sub(1,std::memory_order_relaxed);}
		Owner(const Owner&)=delete;
		Owner& operator=(const Owner&)=delete;
	};
	// Non-reset process counters: read only at a protected quiescent boundary.
	// During concurrent recording the fields do not form an atomic transaction.
	// Issued commands do not establish submission, execution or fence completion.
	inline Snapshot Read() noexcept
	{
		Snapshot value;
		for(std::size_t i=0;i<value.prepareCalls.size();++i)value.prepareCalls[i]=Detail::prepares[i].load(std::memory_order_relaxed);
		for(std::size_t i=0;i<value.liveOwners.size();++i)value.liveOwners[i]=Detail::owners[i].load(std::memory_order_relaxed);
		for(std::size_t i=0;i<value.recordCalls.size();++i)value.recordCalls[i]=Detail::records[i].load(std::memory_order_relaxed);
		value.meshCommandsIssued=Detail::meshes.load(std::memory_order_relaxed);value.computeCommandsIssued=Detail::computes.load(std::memory_order_relaxed);value.imageCopiesIssued=Detail::copies.load(std::memory_order_relaxed);return value;
	}
}
#endif
