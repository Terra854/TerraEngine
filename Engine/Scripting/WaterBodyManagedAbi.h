// Proposed body authoring/disturbance extension; existing read-only Water v1
// records are reused verbatim. Native exports remain parent-owned/unadvertised.
#pragma once
#include "Scripting/ScriptGlue.h"
enum class NativeWaterBodyCopyStatus:std::uint32_t {Success,BufferTooSmall,Unavailable,InvalidArgument};
enum class NativeWaterBodyRequestStatus:std::uint32_t {Unavailable,Pending,Committed,Rejected,Cancelled,Expired};
enum class NativeWaterImpulseStatus:std::uint32_t {Unavailable,Pending,Applied,Dry,Rejected,Stale,PendingResources,Cancelled};
#pragma pack(push,8)
struct NativeWaterBodyAdmission {NativeWaterAbiHeader header{1,24};std::uint64_t requestId=0;NativeWaterBodyRequestStatus status=NativeWaterBodyRequestStatus::Unavailable;std::uint32_t reserved=0;};
struct NativeWaterImpulseRequest
{
	NativeWaterAbiHeader header{1,192};NativeWaterBodyIdentity body{};
	NativeWaterPublicationStamp expected{};NativeWorldPosition position{};
	double radiusMetres=.3,velocityMetresPerSecond=.1;
	std::uint64_t playSessionGeneration=0,authoringLease=0,targetTick=0;
};
struct NativeWaterImpulseReceipt
{
	NativeWaterAbiHeader header{1,152};NativeWaterImpulseStatus status=NativeWaterImpulseStatus::Unavailable;std::uint32_t reason=0;
	std::uint64_t requestId=0;NativeWaterPublicationStamp committedPublication{};NativeWaterBodyIdentity body{};std::uint64_t targetTick=0,appliedEpoch=0,appliedTick=0;double appliedSeconds=0;
};
#pragma pack(pop)
static_assert(sizeof(NativeWaterBodyAdmission)==24&&sizeof(NativeWaterImpulseRequest)==192&&sizeof(NativeWaterImpulseReceipt)==152);
static_assert(offsetof(NativeWaterImpulseRequest,body)==8&&offsetof(NativeWaterImpulseRequest,expected)==64&&offsetof(NativeWaterImpulseRequest,position)==104);
static_assert(offsetof(NativeWaterImpulseRequest,radiusMetres)==152&&offsetof(NativeWaterImpulseRequest,authoringLease)==176);
static_assert(offsetof(NativeWaterImpulseReceipt,appliedEpoch)==128&&offsetof(NativeWaterImpulseReceipt,appliedSeconds)==144);
static_assert(offsetof(NativeWaterImpulseReceipt,requestId)==16&&offsetof(NativeWaterImpulseReceipt,committedPublication)==24&&offsetof(NativeWaterImpulseReceipt,body)==64);
extern "C" {
 TERRAENGINE_API NativeWaterBodyCopyStatus Native_WaterBody_ReadAuthoring(std::uint32_t entity,char*,std::uint32_t capacity,std::uint32_t* required);
 TERRAENGINE_API NativeWaterBodyCopyStatus Native_WaterBody_SubmitEdit(const char*,std::uint32_t bytes,NativeWaterBodyAdmission*);
 TERRAENGINE_API NativeWaterBodyCopyStatus Native_WaterBody_ReadEditReceipt(std::uint64_t,char*,std::uint32_t,std::uint32_t*);
 TERRAENGINE_API NativeWaterStatus Native_Water_RequestImpulse(const NativeWaterImpulseRequest*,NativeWaterImpulseReceipt*);
 TERRAENGINE_API NativeWaterStatus Native_Water_ReadImpulseReceipt(std::uint64_t,NativeWaterImpulseReceipt*);
}
