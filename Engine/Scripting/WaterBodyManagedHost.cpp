#include "Scripting/WaterBodyManagedHost.h"
#include "Core/Object/ObjectManager.h"
#include "Water/WaterSystem.h"
#include <cstring>
#include <limits>
#include <atomic>
namespace {
	using namespace TerraEngine::Water::ManagedBody;
	BodyStore& Bodies(){static BodyStore store;return store;}
	std::atomic<RuntimeStore*> existingImpulses{nullptr};
	RuntimeStore& Impulses(){static RuntimeStore store;existingImpulses.store(&store,std::memory_order_release);return store;}
	// These counters belong exclusively to protected lifecycle callbacks.
	std::uint64_t lastAuthority=0,activeAuthority=0;
	NativeWaterBodyCopyStatus CopyJson(const nlohmann::json& value,char* destination,std::uint32_t capacity,std::uint32_t* required){
		const auto bytes=value.dump();if(bytes.size()>=kBodyEditMaximumBytes)return NativeWaterBodyCopyStatus::Unavailable;
		*required=static_cast<std::uint32_t>(bytes.size()+1);if(capacity<*required)return NativeWaterBodyCopyStatus::BufferTooSmall;
		std::memcpy(destination,bytes.c_str(),*required);return NativeWaterBodyCopyStatus::Success;
	}
	bool CopyArguments(char* destination,std::uint32_t capacity,std::uint32_t* required){if(!required||(!destination&&capacity))return false;*required=0;return true;}
	NativeWaterStatus ReceiptHeader(NativeWaterImpulseReceipt* output){if(!output)return NativeWaterStatus::InvalidArgument;if(output->header.version!=1||output->header.size!=sizeof(*output))return NativeWaterStatus::VersionMismatch;*output={};return NativeWaterStatus::Success;}
}
namespace TerraEngine::Water::ManagedBody {
	void BeginRuntimeAuthorityProtected() noexcept {activeAuthority=lastAuthority==UINT64_MAX?0:++lastAuthority;Bodies().ActivateProtected(activeAuthority);try{Impulses().SetAuthorityProtected(activeAuthority);}catch(...){activeAuthority=0;Bodies().ActivateProtected(0);}}
	void EndRuntimeAuthorityProtected() noexcept {activeAuthority=0;Bodies().ActivateProtected(0);if(auto* owner=existingImpulses.load(std::memory_order_acquire))owner->SetAuthorityProtected(0);}
	void CaptureRuntimeBodiesProtected(std::uint64_t frame) noexcept {
		if(!activeAuthority)return;try{std::string reason;if(Bodies().CaptureProtected(ObjectManager::instance(),activeAuthority,frame,reason))return;}catch(...){}
		// A failed protected capture revokes published leases until a later good
		// capture; it never leaves a stale authoring read admissible.
		Bodies().InvalidateProtected();RevokeRuntimeBodyImpulsesProtected();
	}
	void DispatchRuntimeBodyRequestsProtected(){if(activeAuthority)Bodies().DispatchProtected(ObjectManager::instance(),Scene::SceneMutationQueue::Instance(),activeAuthority);}
	std::vector<WaterRuntimeImpulseRequest> CollectRuntimeBodyImpulsesProtected(std::shared_ptr<const WaterSurfaceState> base,std::span<const std::shared_ptr<const WaterPoolPreparedResources>> ready,std::uint64_t generation){
		try{return Impulses().CollectProtected(Bodies(),ObjectManager::instance(),std::move(base),ready,generation);}catch(...){Impulses().FailProtected(generation);throw;}
	}
	void FinishRuntimeBodyImpulsesProtected(std::uint64_t generation,const WaterRuntimeOwnerAdoption& adoption,const WaterPublication& committed) noexcept {if(auto* owner=existingImpulses.load(std::memory_order_acquire))owner->FinishProtected(generation,adoption,committed);}
	void FailRuntimeBodyImpulsesProtected(std::uint64_t generation,bool retry) noexcept {if(auto* owner=existingImpulses.load(std::memory_order_acquire))owner->FailProtected(generation,retry);}
	void RevokeRuntimeBodyImpulsesProtected() noexcept {if(auto* owner=existingImpulses.load(std::memory_order_acquire))owner->RevokeProtected();}
}
extern "C" {
	NativeWaterBodyCopyStatus Native_WaterBody_ReadAuthoring(std::uint32_t entity,char* destination,std::uint32_t capacity,std::uint32_t* required){
		if(!CopyArguments(destination,capacity,required))return NativeWaterBodyCopyStatus::InvalidArgument;
		try{const auto row=Bodies().ReadSnapshot(entity);if(row)return CopyJson({{"schemaVersion",1},{"snapshot",EncodeAuthoringSnapshot(*row)}},destination,capacity,required);}catch(...){}return NativeWaterBodyCopyStatus::Unavailable;
	}
	NativeWaterBodyCopyStatus Native_WaterBody_SubmitEdit(const char* payload,std::uint32_t bytes,NativeWaterBodyAdmission* output){
		if(!output||output->header.version!=1||output->header.size!=sizeof(*output)||output->reserved)return NativeWaterBodyCopyStatus::InvalidArgument;*output={};
		if(!payload||!bytes||bytes>kBodyEditMaximumBytes)return NativeWaterBodyCopyStatus::InvalidArgument;
		try{std::string reason;const auto receipt=Bodies().Submit({payload,bytes},reason);if(receipt){output->requestId=receipt->requestId;output->status=receipt->status;}else output->status=NativeWaterBodyRequestStatus::Rejected;return NativeWaterBodyCopyStatus::Success;}catch(...){}return NativeWaterBodyCopyStatus::Unavailable;
	}
	NativeWaterBodyCopyStatus Native_WaterBody_ReadEditReceipt(std::uint64_t id,char* destination,std::uint32_t capacity,std::uint32_t* required){
		if(!CopyArguments(destination,capacity,required)||!id)return NativeWaterBodyCopyStatus::InvalidArgument;
		try{const auto row=Bodies().Read(id);if(row)return CopyJson(EncodeBodyReceipt(*row),destination,capacity,required);}catch(...){}return NativeWaterBodyCopyStatus::Unavailable;
	}
	NativeWaterStatus Native_Water_RequestImpulse(const NativeWaterImpulseRequest* packet,NativeWaterImpulseReceipt* output){
		const auto header=ReceiptHeader(output);if(header!=NativeWaterStatus::Success)return header;if(!packet)return NativeWaterStatus::InvalidArgument;
		if(packet->header.version!=1||packet->header.size!=sizeof(*packet))return NativeWaterStatus::VersionMismatch;
		try{const auto copied=*packet;
			// Acquire releases the publication lock before inbox admission. No
			// inbox holder may re-enter WaterSystem during native completion.
			const auto current=TerraEngine::Water::WaterSystem::Instance().AcquireRuntimePublication();
			*output=Impulses().Submit(copied,Bodies(),current);return NativeWaterStatus::Success;
		}catch(...){}return NativeWaterStatus::Unavailable;
	}
	NativeWaterStatus Native_Water_ReadImpulseReceipt(std::uint64_t id,NativeWaterImpulseReceipt* output){
		const auto header=ReceiptHeader(output);if(header!=NativeWaterStatus::Success)return header;if(!id)return NativeWaterStatus::InvalidArgument;
		try{const auto row=Impulses().Read(id);if(row){*output=*row;return NativeWaterStatus::Success;}}catch(...){}return NativeWaterStatus::Unavailable;
	}
}
