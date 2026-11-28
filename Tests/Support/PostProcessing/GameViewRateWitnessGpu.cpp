#include "GameViewRateWitnessGpu.h"
#include "Renderer/RenderTypes.h"
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace TerraEngine::TestSupport
{
	namespace
	{
		void Need(bool value,const char* detail){if(!value)throw std::runtime_error(detail);}
		void Fail(std::string& reason,const char* message) noexcept {try{reason=message;}catch(...){reason.clear();}}
		std::atomic<std::uint64_t> nextRecording{1};
		void BufferBarrier(VkCommandBuffer command,VkBuffer buffer,VkDeviceSize offset,VkDeviceSize size,
			VkPipelineStageFlags beforeStage,VkAccessFlags beforeAccess,VkPipelineStageFlags afterStage,VkAccessFlags afterAccess) noexcept
		{
			VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};barrier.buffer=buffer;barrier.offset=offset;barrier.size=size;
			barrier.srcAccessMask=beforeAccess;barrier.dstAccessMask=afterAccess;barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
			vkCmdPipelineBarrier(command,beforeStage,afterStage,0,0,nullptr,1,&barrier,0,nullptr);
		}
	}
	struct GameViewRateWitnessGpu::State
	{
		VkDevice device=VK_NULL_HANDLE;VmaAllocator allocator=VK_NULL_HANDLE;
		VkBuffer native=VK_NULL_HANDLE,upload=VK_NULL_HANDLE,readback=VK_NULL_HANDLE;
		VmaAllocation nativeAllocation=VK_NULL_HANDLE,uploadAllocation=VK_NULL_HANDLE,readbackAllocation=VK_NULL_HANDLE;
		VkDescriptorSetLayout layout=VK_NULL_HANDLE;VkDescriptorPool pool=VK_NULL_HANDLE;VkDescriptorSet descriptor=VK_NULL_HANDLE;
		GameViewRateWitness::Header header;RateWitnessIdentity identity;std::vector<std::uint32_t> mask;
		std::uint64_t recordingId=0;VkCommandBuffer command=VK_NULL_HANDLE;bool ended=false;
		std::optional<RateWitnessSubmission> submission;mutable std::mutex mutex;
		~State(){
			// Parent submission ledger, not this destructor, proves GPU completion.
			if(pool)vkDestroyDescriptorPool(device,pool,nullptr);if(layout)vkDestroyDescriptorSetLayout(device,layout,nullptr);
			if(native)vmaDestroyBuffer(allocator,native,nativeAllocation);if(upload)vmaDestroyBuffer(allocator,upload,uploadAllocation);if(readback)vmaDestroyBuffer(allocator,readback,readbackAllocation);
		}
	};
	GameViewRateWitnessGpu::GameViewRateWitnessGpu(std::unique_ptr<State> value):state(std::move(value)){}
	GameViewRateWitnessGpu::~GameViewRateWitnessGpu()=default;
	const GameViewRateWitness::Header& GameViewRateWitnessGpu::Header() const noexcept{return state->header;}
	VkDescriptorSet GameViewRateWitnessGpu::DescriptorSet() const noexcept{return state->descriptor;}
	VkDescriptorSetLayout GameViewRateWitnessGpu::DescriptorSetLayout() const noexcept{return state->layout;}
	std::span<const std::uint32_t> GameViewRateWitnessGpu::EligibleMask() const noexcept{return state->mask;}
	std::shared_ptr<GameViewRateWitnessGpu> GameViewRateWitnessGpu::Create(VkPhysicalDevice physical,VkDevice device,VmaAllocator allocator,
		const GameViewRateWitness::Header& header,std::span<const std::uint32_t> mask,const RateWitnessIdentity& identity,std::string& reason) noexcept
	{
		try{
			using namespace GameViewRateWitness;Need(physical&&device&&allocator,"Witness requires actual device/allocator.");
			VmaAllocatorInfo actual{};vmaGetAllocatorInfo(allocator,&actual);Need(actual.device==device&&actual.physicalDevice==physical,"Witness allocator belongs to another device.");
			Need(ValidateHistogram(header,{})==HistogramValidation::NoEligible&&mask.size()==header.maskWordCount,"Witness header/mask ABI is malformed.");
			Need(identity.frameId&&identity.settingsRevision&&identity.targetGeneration&&identity.view.lifetimeGeneration
				&&identity.lifecycle.rendererSessionGeneration&&identity.lifecycle.backendResourceGeneration,"Witness needs exact native frame/view/resource ownership.");
			Need(identity.rateImageGeneration||header.allowedRateMask==1u,"Coarse-capable witness requires an actual rate image owner.");
			Need(identity.view.viewType==RenderViewType::Game&&(identity.view.outputKind==RenderOutputKind::GameView||identity.view.outputKind==RenderOutputKind::MainRuntimeView),"Witness cannot substitute a Scene/dedicated view for actual Game output.");
			Need(identity.frameId==(std::uint64_t(header.frameIdHigh)<<32u|header.frameIdLow)&&identity.rasterExtent.width==header.rasterWidth&&identity.rasterExtent.height==header.rasterHeight,"Witness shader header differs from native frame/extent.");
			const auto pixels=std::uint64_t(header.rasterWidth)*header.rasterHeight;Need(pixels*header.rasterSamples<=std::numeric_limits<std::uint32_t>::max(),"Witness counter upper bound could overflow.");
			bool nonempty=false;for(const auto word:mask)nonempty=nonempty||word!=0u;Need(nonempty,"An empty eligible mask is not a witness fixture.");
			const auto bits=static_cast<std::uint32_t>(pixels%32u);Need(!bits||(mask.back()&~((1u<<bits)-1u))==0u,"Witness mask has nonzero trailing bits.");
			VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(physical,&properties);Need(header.bufferBytes<=properties.limits.maxStorageBufferRange,"Witness buffer exceeds actual storage range.");
			auto candidate=std::make_unique<State>();candidate->device=device;candidate->allocator=allocator;candidate->header=header;candidate->identity=identity;candidate->mask.assign(mask.begin(),mask.end());
			auto id=nextRecording.load(std::memory_order_relaxed);for(;;){Need(id&&id<std::numeric_limits<std::uint64_t>::max(),"Witness recording identity exhausted.");if(nextRecording.compare_exchange_weak(id,id+1,std::memory_order_relaxed))break;}candidate->recordingId=id;
			const auto make=[&](VkDeviceSize bytes,VkBufferUsageFlags usage,bool host,bool read,VkBuffer& buffer,VmaAllocation& allocation){
				VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};info.size=bytes;info.usage=usage;info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
				VmaAllocationCreateInfo memory{};memory.usage=host?VMA_MEMORY_USAGE_AUTO:VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
				if(host){memory.requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;memory.flags=read?VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT:VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;}
				Need(vmaCreateBuffer(allocator,&info,&memory,&buffer,&allocation,nullptr)==VK_SUCCESS,"Witness buffer allocation failed.");
			};
			make(header.bufferBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,false,false,candidate->native,candidate->nativeAllocation);
			make(header.countersOffsetBytes,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,true,false,candidate->upload,candidate->uploadAllocation);
			make(sizeof(Counters),VK_BUFFER_USAGE_TRANSFER_DST_BIT,true,true,candidate->readback,candidate->readbackAllocation);
			void* mapped=nullptr;Need(vmaMapMemory(allocator,candidate->uploadAllocation,&mapped)==VK_SUCCESS,"Witness upload mapping failed.");
			{struct Unmap{VmaAllocator a;VmaAllocation b;~Unmap(){vmaUnmapMemory(a,b);}}unmap{allocator,candidate->uploadAllocation};Need(mapped,"Witness upload has no mapped address.");
				std::memset(mapped,0,header.countersOffsetBytes);std::memcpy(mapped,&header,sizeof(header));std::memcpy(static_cast<std::uint8_t*>(mapped)+header.maskOffsetBytes,mask.data(),mask.size_bytes());
				Need(vmaFlushAllocation(allocator,candidate->uploadAllocation,0,header.countersOffsetBytes)==VK_SUCCESS,"Witness upload flush failed.");}
			const VkDescriptorSetLayoutBinding binding{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
			VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};layout.bindingCount=1;layout.pBindings=&binding;
			Need(vkCreateDescriptorSetLayout(device,&layout,nullptr,&candidate->layout)==VK_SUCCESS,"Witness descriptor layout failed.");
			const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1};VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=1;pool.poolSizeCount=1;pool.pPoolSizes=&size;
			Need(vkCreateDescriptorPool(device,&pool,nullptr,&candidate->pool)==VK_SUCCESS,"Witness descriptor pool failed.");
			VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=candidate->pool;allocate.descriptorSetCount=1;allocate.pSetLayouts=&candidate->layout;
			Need(vkAllocateDescriptorSets(device,&allocate,&candidate->descriptor)==VK_SUCCESS,"Witness private descriptor allocation failed.");
			const VkDescriptorBufferInfo buffer{candidate->native,0,header.bufferBytes};VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};write.dstSet=candidate->descriptor;write.dstBinding=0;write.descriptorCount=1;write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;write.pBufferInfo=&buffer;
			vkUpdateDescriptorSets(device,1,&write,0,nullptr);reason.clear();return std::shared_ptr<GameViewRateWitnessGpu>(new GameViewRateWitnessGpu(std::move(candidate)));
		}catch(const std::exception&e){Fail(reason,e.what());return {};}catch(...){Fail(reason,"Witness allocation failed.");return {};}
	}
	std::optional<RateWitnessRecording> GameViewRateWitnessGpu::RecordBegin(VkCommandBuffer command,std::string& reason) noexcept
	{
		try{std::lock_guard guard(state->mutex);Need(command&&!state->command,"Witness records exactly one protected command.");
			RateWitnessRecording recording{shared_from_this(),state->recordingId,command};reason.clear();
			const VkBufferCopy copy{0,0,state->header.countersOffsetBytes};vkCmdCopyBuffer(command,state->upload,state->native,1,&copy);
			vkCmdFillBuffer(command,state->native,state->header.countersOffsetBytes,sizeof(GameViewRateWitness::Counters),0u);
			BufferBarrier(command,state->native,0,state->header.bufferBytes,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT);
			state->command=command;return recording;
		}catch(const std::exception&e){Fail(reason,e.what());return {};}catch(...){Fail(reason,"Witness begin recording failed.");return {};}
	}
	bool GameViewRateWitnessGpu::RecordEnd(const RateWitnessRecording& recording,std::string& reason) noexcept
	{
		try{std::lock_guard guard(state->mutex);Need(recording.lifetime.get()==this&&recording.recordingId==state->recordingId&&recording.command==state->command&&state->command&&!state->ended,"Witness end does not own the exact recording.");
			reason.clear();const auto bytes=sizeof(GameViewRateWitness::Counters);
			BufferBarrier(state->command,state->native,state->header.countersOffsetBytes,bytes,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
			const VkBufferCopy copy{state->header.countersOffsetBytes,0,bytes};vkCmdCopyBuffer(state->command,state->native,state->readback,1,&copy);
			BufferBarrier(state->command,state->readback,0,bytes,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT);state->ended=true;return true;
		}catch(const std::exception&e){Fail(reason,e.what());return false;}catch(...){Fail(reason,"Witness end recording failed.");return false;}
	}
	bool GameViewRateWitnessGpu::MarkSubmitted(const RateWitnessRecording& recording,const RateWitnessSubmission& submission,std::string& reason) noexcept
	{
		try{std::lock_guard guard(state->mutex);Need(recording.lifetime.get()==this&&recording.recordingId==state->recordingId&&recording.command==state->command&&state->ended
			&&submission.command==state->command&&submission.fence&&submission.fenceEpoch&&submission.submitSerial,"Witness submission lacks exact ended command/new fence epoch.");
			Need(!state->submission||*state->submission==submission,"Witness already belongs to another submission.");state->submission=submission;reason.clear();return true;
		}catch(const std::exception&e){Fail(reason,e.what());return false;}catch(...){Fail(reason,"Witness submission retention failed.");return false;}
	}
	bool GameViewRateWitnessGpu::ReadCompleted(const RateWitnessSubmission& submission,VkResult observed,RateWitnessResult& output,std::string& reason) const noexcept
	{
		try{std::lock_guard guard(state->mutex);Need(state->submission&&*state->submission==submission&&observed==VK_SUCCESS,"Witness histogram requires completion of its exact submitted fence epoch.");
			RateWitnessResult candidate;candidate.identity=state->identity;candidate.submission=submission;candidate.header=state->header;candidate.recordingId=state->recordingId;
			void* mapped=nullptr;Need(vmaMapMemory(state->allocator,state->readbackAllocation,&mapped)==VK_SUCCESS,"Witness readback mapping failed.");
			{struct Unmap{VmaAllocator a;VmaAllocation b;~Unmap(){vmaUnmapMemory(a,b);}}unmap{state->allocator,state->readbackAllocation};Need(mapped,"Witness readback has no mapped address.");
				Need(vmaInvalidateAllocation(state->allocator,state->readbackAllocation,0,sizeof(candidate.counters))==VK_SUCCESS,"Witness readback invalidation failed.");std::memcpy(&candidate.counters,mapped,sizeof(candidate.counters));}
			candidate.validation=GameViewRateWitness::ValidateHistogram(candidate.header,candidate.counters);output=std::move(candidate);reason.clear();return true;
		}catch(const std::exception&e){Fail(reason,e.what());return false;}catch(...){Fail(reason,"Completed witness histogram unavailable.");return false;}
	}
}

