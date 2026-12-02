// Explicit metadata query only: no submission, device wait, enumeration,
// adapter-selection override, NVML dependency or mutable native state.
#include "VulkanContext.h"
#include "VulkanCommonIncludes.h"
#include "VulkanContextImpl.h"
#include <algorithm>
#include <mutex>

std::optional<TerraEngine::Renderer::Vulkan::PhysicalDeviceFacts>
VulkanContext::ReadPhysicalDeviceFacts() const
{
	if (!impl)
		return std::nullopt;
	// Protect the selected physical-device/instance lifetime. Do not take the
	// stats mutex or call this from ordinary per-frame recovery/capture polling.
	std::lock_guard<std::recursive_mutex> lock(impl->deviceStateMutex);
	if (!impl->instance || !impl->physicalDevice || !vkGetPhysicalDeviceProperties2)
		return std::nullopt;
	VkPhysicalDeviceIDProperties identity{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
	VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
	properties.pNext = &identity;
	vkGetPhysicalDeviceProperties2(impl->physicalDevice, &properties);
	TerraEngine::Renderer::Vulkan::PhysicalDeviceFacts result;
	result.name = properties.properties.deviceName;
	result.vendorId = properties.properties.vendorID;
	result.deviceId = properties.properties.deviceID;
	result.deviceType = static_cast<std::uint32_t>(properties.properties.deviceType);
	result.driverVersion = properties.properties.driverVersion;
	result.apiVersion = properties.properties.apiVersion;
	static_assert(VK_UUID_SIZE == 16);
	std::copy_n(identity.deviceUUID, result.deviceUuid.size(), result.deviceUuid.begin());
	std::copy_n(identity.driverUUID, result.driverUuid.size(), result.driverUuid.begin());
	result.renderSessionGeneration = impl->renderSessionGeneration;
	result.backendResourceGeneration = impl->backendResourceGeneration;
	return result;
}
