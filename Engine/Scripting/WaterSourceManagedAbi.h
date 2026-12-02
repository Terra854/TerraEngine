// Copied native ABI for the bounded managed WaterSource facade.
#pragma once
#include "Core/Export.h"
#include <cstdint>
#include <cstddef>
enum class NativeWaterSourceCopyStatus:std::uint32_t {Success,BufferTooSmall,Unavailable,InvalidArgument};
enum class NativeWaterSourceRequestStatus:std::uint32_t {Unavailable,Pending,Committed,Rejected,Cancelled,Expired};
struct NativeWaterSourceAdmission {std::uint32_t version=1,size=24;std::uint64_t requestId=0;NativeWaterSourceRequestStatus status=NativeWaterSourceRequestStatus::Unavailable;std::uint32_t reserved=0;};
static_assert(sizeof(NativeWaterSourceAdmission)==24&&offsetof(NativeWaterSourceAdmission,requestId)==8&&offsetof(NativeWaterSourceAdmission,status)==16);
// Read required includes NUL; null+0 is copy sizing only. JSON UTF8 <=64KiB.
// Submit validates fixed admission header before doing work and is a single
// mutating call; it must never use copy-buffer sizing to enqueue a second time.
extern "C" {
	TERRAENGINE_API NativeWaterSourceCopyStatus Native_WaterSource_Read(std::uint32_t entity,char*,std::uint32_t capacity,std::uint32_t* required);
	TERRAENGINE_API NativeWaterSourceCopyStatus Native_WaterSource_Submit(const char* payload,std::uint32_t bytes,NativeWaterSourceAdmission*);
	TERRAENGINE_API NativeWaterSourceCopyStatus Native_WaterSource_ReadReceipt(std::uint64_t requestId,char*,std::uint32_t capacity,std::uint32_t* required);
}
