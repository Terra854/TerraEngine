// Native retained Water draws. No global descriptors or live ECS are used.
#include "VulkanWaterPass.h"
#include "VulkanWaterSpillPipeline.h"
#include "Water/WaterBoundary.h"
#include "Renderer/Frame/WaterOceanViewPreparation.h"
#include "VulkanPostProcessMotionPipeline.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Tests/Support/PostProcessing/GameViewRateWitnessGpu.h"
#include "Resource/ResourceManager.h"
#include "Tests/Support/Water/WaterEdgeProbeHooks.h"
#include "Tests/Support/Water/WaterNativeTrace.h"
#include "Tests/Support/Water/WaterFineRateProbeHooks.h"
#include "Tests/Support/Water/WaterFineRateMask.h"
#include "Tests/Support/Water/WaterFineRateScope.h"
#include "Tests/Support/Water/WaterVisibleDepthNormalNativeStage.h"
#include "Renderer/VirtualGeometry/Geometry/VirtualGeometryPackedVertex.h"
#include "File Formats/TerraEngineMeshFile.h"
#include "Renderer/GraphicsSettings/GraphicsSettingsCatalog.h"
#include <glm/gtc/matrix_inverse.hpp>
#include <unordered_map>
#include <atomic>
#endif

namespace TerraEngine::Renderer::Vulkan
{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	namespace
	{
		std::array<std::atomic<std::uint64_t>,static_cast<std::size_t>(WaterPassPrepareKind::Count)> waterPrepareCalls{};
		std::array<std::atomic<std::uint64_t>,static_cast<std::size_t>(WaterPassOwnerKind::Count)> waterLiveOwners{};
		std::atomic<std::uint64_t> waterMeshCommands{},waterComputeCommands{};
		std::atomic<std::uint64_t> waterNormalAllocations{},waterNormalReuses{},waterNormalFallbacks{},waterNormalLiveImages{};
		void ObserveWaterPrepare(WaterPassPrepareKind kind) noexcept {waterPrepareCalls[static_cast<std::size_t>(kind)].fetch_add(1,std::memory_order_relaxed);}
		// Count the real retained C++ owner, including partially prepared owners
		// that unwind after failure. No GPU allocation count is inferred from it.
		struct WaterPassOwnerObservation
		{
			WaterPassOwnerKind kind;
			explicit WaterPassOwnerObservation(WaterPassOwnerKind value) noexcept:kind(value){waterLiveOwners[static_cast<std::size_t>(kind)].fetch_add(1,std::memory_order_relaxed);}
			~WaterPassOwnerObservation(){waterLiveOwners[static_cast<std::size_t>(kind)].fetch_sub(1,std::memory_order_relaxed);}
			WaterPassOwnerObservation(const WaterPassOwnerObservation&)=delete;
			WaterPassOwnerObservation& operator=(const WaterPassOwnerObservation&)=delete;
		};
	}
	WaterPassActivitySnapshot ReadWaterPassActivity() noexcept
	{
		WaterPassActivitySnapshot value;
		for(std::size_t i=0;i<value.prepareCalls.size();++i)value.prepareCalls[i]=waterPrepareCalls[i].load(std::memory_order_relaxed);
		for(std::size_t i=0;i<value.liveOwners.size();++i)value.liveOwners[i]=waterLiveOwners[i].load(std::memory_order_relaxed);
		value.meshCommandsIssued=waterMeshCommands.load(std::memory_order_relaxed);value.computeCommandsIssued=waterComputeCommands.load(std::memory_order_relaxed);
		value.receiverNormalAllocations=waterNormalAllocations.load(std::memory_order_relaxed);value.receiverNormalReuses=waterNormalReuses.load(std::memory_order_relaxed);
		value.receiverNormalFallbacks=waterNormalFallbacks.load(std::memory_order_relaxed);value.receiverNormalLiveImages=waterNormalLiveImages.load(std::memory_order_relaxed);return value;
	}
#endif
	namespace
	{
		using namespace WaterDraft;
		void Require(bool value,const char* reason) {if(!value) throw std::runtime_error(reason);}
		bool SameExtent(VkExtent2D a,VkExtent2D b) {return a.width==b.width && a.height==b.height;}
		bool Hdr(VkFormat f) {return f==VK_FORMAT_R16G16B16A16_SFLOAT || f==VK_FORMAT_R32G32B32A32_SFLOAT;}
		bool Depth(VkFormat f) {return f==VK_FORMAT_D32_SFLOAT || f==VK_FORMAT_D16_UNORM || f==VK_FORMAT_R32_SFLOAT;}

		void QualifyImage(VkPhysicalDevice physical,const WaterBorrowedImage& image,VkImageUsageFlags need)
		{
			Require(image.image && image.view && image.extent.width && image.extent.height && (image.usage&need)==need,"Water image lacks exact handles, extent or usage.");
			VkImageFormatProperties properties{};
			Require(vkGetPhysicalDeviceImageFormatProperties(physical,image.format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,image.usage,0,&properties)==VK_SUCCESS
				&& (properties.sampleCounts&image.samples) && image.extent.width<=properties.maxExtent.width
				&& image.extent.height<=properties.maxExtent.height,"Water image format/usage/sample tuple is unsupported.");
		}
		// Qualification is cold-path and reads actual compiled descriptor use.
		// A foundation shader cannot accidentally certify the optical settings.
		std::uint32_t WaterOpticalBindingMask(std::span<const std::uint32_t> words)
		{
			if(words.size()<5||words[0]!=0x07230203u)return 0;
			std::vector<std::pair<std::uint32_t,std::uint32_t>> bindings;std::vector<std::uint32_t> variables;
			for(std::size_t i=5;i<words.size();){const auto n=words[i]>>16u,op=words[i]&65535u;if(!n||n>words.size()-i)return 0;
				if(op==71u&&n==4u){if(words[i+2]==33u)bindings.emplace_back(words[i+1],words[i+3]);if(words[i+2]==34u&&words[i+3]==1u)variables.push_back(words[i+1]);}i+=n;}
			std::uint32_t mask=0;for(auto id:variables){const auto item=std::find_if(bindings.begin(),bindings.end(),[&](const auto& pair){return pair.first==id;});if(item==bindings.end()||item->second>5u)return 0;mask|=1u<<item->second;}return mask;
		}
		VkShaderModule Module(VkDevice device,std::span<const std::uint32_t> words,std::uint32_t model)
		{
			Require(words.size()>=5 && words[0]==0x07230203u,"Water SPIR-V header is invalid.");bool entry=false;
			for(std::size_t i=5;i<words.size();) {
				const auto n=words[i]>>16u,op=words[i]&65535u;Require(n && n<=words.size()-i,"Water SPIR-V instruction is truncated.");
				if(op==15u && n>=4u && words[i+1]==model) {
					const auto* name=reinterpret_cast<const char*>(words.data()+i+3);
					Require(!entry && std::memchr(name,0,(n-3u)*4u) && std::strcmp(name,"main")==0,"Water stage entry point differs.");entry=true;
				} i+=n;
			}
			Require(entry,"Water SPIR-V has no required native stage.");VkShaderModule module{};
			VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};info.codeSize=words.size_bytes();info.pCode=words.data();
			Require(vkCreateShaderModule(device,&info,nullptr,&module)==VK_SUCCESS,"Water shader module creation failed.");return module;
		}
	}


#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	namespace
	{
		bool MentionsWaterRateWitness(std::span<const std::uint32_t> words) noexcept
		{
			if(words.size()<5u) return true;
			for(std::size_t i=5u;i<words.size();) {
				const auto n=words[i]>>16u,op=words[i]&65535u;if(!n || n>words.size()-i) return true;
				if((op==17u && n==2u && words[i+1]==4422u) || (op==71u && n==4u
					&& ((words[i+2]==11u && words[i+3]==4444u) || (words[i+2]==34u && words[i+3]==2u)))) return true;
				i+=n;
			} return false;
		}
	}
	bool QualifiesWaterRateWitnessShader(std::span<const std::uint32_t> words) noexcept
	{
		try {
			if(words.size()<5u || words[0]!=0x07230203u) return false;
			bool capability=false,builtin=false,atomic=false,entry=false,functionOpen=false,functionSeen=false;std::uint32_t floatId=0,uintId=0;
			std::unordered_map<std::uint32_t,std::uint32_t> sets,bindings,locations,pointers,vectors,outputs;
			for(std::size_t i=5u;i<words.size();) {
				const auto n=words[i]>>16u,op=words[i]&65535u;if(!n || n>words.size()-i) return false;
				const auto* w=words.data()+i;
				if(op==17u && n==2u && w[1]==4422u) capability=true;
				if(op==234u) atomic=true;
				if(op==54u) { if(functionOpen) return false; functionOpen=true;functionSeen=true; }
				if(op==56u) { if(!functionOpen) return false; functionOpen=false; }
				if(op==15u) { if(n<5u || entry || w[1]!=4u || w[3]!=0x6e69616du || w[4]!=0u) return false; entry=true; }
				if(op==71u && n==4u) {
					if(w[2]==11u && w[3]==4444u) builtin=true;
					if(w[2]==11u && (w[3]==22u || w[3]==20u)) return false; // No depth/coverage override.
					if(w[2]==34u) sets[w[1]]=w[3]; if(w[2]==33u) bindings[w[1]]=w[3]; if(w[2]==30u) locations[w[1]]=w[3];
				}
				if(op==22u && n==3u && w[2]==32u) floatId=w[1];
				if(op==21u && n==4u && w[2]==32u && w[3]==0u) uintId=w[1];
				if(op==23u && n==4u && w[3]==4u) vectors[w[1]]=w[2];
				if(op==32u && n==4u) pointers[w[1]]=w[3];
				if(op==59u && n>=4u) { if(w[3]==9u) return false; if(w[3]==3u) outputs[w[2]]=w[1]; }
				i+=n;
			}
			bool privateSet=false;std::uint32_t surface=0,opaque=0,optical=0;
			// Match the real fragment layout. Binding 5 is the read-only local
			// foam grid. The optional spill-normal buffer at 4 is mesh-stage only.
			constexpr std::uint32_t surfaceInputs=(1u<<0u)|(1u<<3u)|(1u<<5u);
			for(const auto& [id,set]:sets) {
				if(!bindings.contains(id)) return false;const auto binding=bindings.at(id);
				if(set==0u) {
					if(binding>5u) return false;
					const auto bit=1u<<binding;
					if(!(surfaceInputs&bit) || (surface&bit)) return false;
					surface|=bit;continue;
				}
				if(set==1u) { if(binding>5u) return false; if(binding<2u)opaque|=1u<<binding;else optical|=1u<<binding; continue; }
				if(set!=2u || binding!=0u || privateSet) return false;privateSet=true;
			}
			std::uint32_t mask=0;
			for(const auto& [id,pointer]:outputs) {
				if(!locations.contains(id) || locations.at(id)>1u || !pointers.contains(pointer)) return false;
				const auto location=locations.at(id),vector=pointers.at(pointer);if(!vectors.contains(vector) || (mask&(1u<<location))) return false;
				if(vectors.at(vector)!=(location==0u ? floatId : uintId)) return false;mask|=1u<<location;
			}
			return capability && builtin && atomic && entry && privateSet && surface==surfaceInputs && opaque==3u
				&& (optical==0u||optical==60u) && mask==3u && functionSeen && !functionOpen;
		} catch(...) { return false; }
	}
	// This cold-path parser accepts only our exact five-output, read-only observer.
	// It cannot qualify a fragment that changes depth, coverage, or descriptor ownership.
	bool QualifiesWaterVisibleDepthNormalShader(std::span<const std::uint32_t> words,VkSampleCountFlagBits samples) noexcept
	{
		try {
			if(words.size()<5u || words[0]!=0x07230203u || (samples!=VK_SAMPLE_COUNT_1_BIT && samples!=VK_SAMPLE_COUNT_4_BIT))return false;
			bool entry=false,function=false,seen=false,sample=false,marker=false;std::uint32_t floatId=0,uintId=0;
			std::unordered_map<std::uint32_t,std::uint32_t> locations,pointers,vectors,outputs,specs,defaults,types;
			for(std::size_t i=5;i<words.size();) {
				const auto n=words[i]>>16u,op=words[i]&65535u;if(!n||n>words.size()-i)return false;const auto*w=words.data()+i;
				if(op==15u){if(n<5||entry||w[1]!=4u||w[3]!=0x6e69616du||w[4])return false;entry=true;}
				if(op==54u){if(function)return false;function=true;seen=true;}if(op==56u){if(!function)return false;function=false;}
				if(op>=227u&&op<=242u)return false; // No instrumentation storage writes/atomics in the material.
				if(op==71u&&n==4u){if(w[2]==11u){if(w[3]==22u||w[3]==20u||w[3]==4444u)return false;if(w[3]==18u)sample=true;}
					if(w[2]==34u&&w[3]>1u)return false;if(w[2]==30u)locations[w[1]]=w[3];if(w[2]==1u)specs[w[1]]=w[3];}
				if(op==22u&&n==3u&&w[2]==32u)floatId=w[1];if(op==21u&&n==4u&&w[2]==32u&&!w[3])uintId=w[1];
				if(op==23u&&n==4u&&w[3]==4u)vectors[w[1]]=w[2];if(op==32u&&n==4u)pointers[w[1]]=w[3];
				if(op==50u&&n==4u){defaults[w[2]]=w[3];types[w[2]]=w[1];}
				if(op==59u&&n>=4u){if(w[3]==9u)return false;if(w[3]==3u)outputs[w[2]]=w[1];}i+=n;
			}
			for(const auto&[id,spec]:specs)if(spec==27042u){if(marker||!defaults.contains(id)||defaults.at(id)!=0x57444e32u||types.at(id)!=uintId)return false;marker=true;}
			std::uint32_t mask=0;for(const auto&[id,type]:outputs){if(!locations.contains(id)||!pointers.contains(type))return false;const auto loc=locations.at(id),vec=pointers.at(type);
				if(loc>4u||(mask&(1u<<loc))||!vectors.contains(vec)||vectors.at(vec)!=((loc==1u||loc==4u)?uintId:floatId))return false;mask|=1u<<loc;}
			return entry&&seen&&!function&&marker&&mask==31u&&sample==(samples==VK_SAMPLE_COUNT_4_BIT);
		}catch(...){return false;}
	}

#endif

	struct WaterPassPipeline
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterPassOwnerObservation activity{WaterPassOwnerKind::SurfacePipeline};
#endif
		VkDevice device{};VkPhysicalDevice physical{};WaterRasterTarget target;
		VkDescriptorSetLayout storageLayout{},imageLayout{};VkPipelineLayout layout{};VkPipeline pipeline{};
		OceanShapeMode oceanFamily=OceanShapeMode::LegacyFinite;
		std::uint32_t maximumGroups=0;VkDeviceSize maximumStorage=0,storageAlignment=1;bool opticsEnabled=false,spillNormals=false;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		VkDescriptorSetLayout rateWitnessLayout{}; bool rateWitness=false;
		std::vector<std::uint32_t> probeMesh;
		bool probeMeshEnabled=false,probeSamplesEnabled=false;
		std::vector<std::uint32_t> visibleMesh,visibleFragment;
		bool visibleMeshEnabled=false,visibleSamplesEnabled=false;VkPipelineCache visibleCache{};
#endif
		~WaterPassPipeline() {
			if(pipeline) vkDestroyPipeline(device,pipeline,nullptr);if(layout) vkDestroyPipelineLayout(device,layout,nullptr);
			#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			if(rateWitnessLayout) vkDestroyDescriptorSetLayout(device,rateWitnessLayout,nullptr);
#endif
			if(imageLayout) vkDestroyDescriptorSetLayout(device,imageLayout,nullptr);if(storageLayout) vkDestroyDescriptorSetLayout(device,storageLayout,nullptr);
		}
	};
	std::shared_ptr<WaterPassPipeline> PrepareWaterPassPipeline(const WaterPipelineRequest& input,std::string& reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		ObserveWaterPrepare(WaterPassPrepareKind::SurfacePipeline);
#endif
		VkShaderModule mesh{},fragment{};
		try {
			Require(input.physicalDevice && input.device && input.target.owner && input.target.renderPass && input.target.targetGeneration
				&& input.target.rendererGeneration && input.target.backendGeneration && input.target.viewId
				&& input.meshShaderEnabled && vkCmdDrawMeshTasksEXT,"Water needs an actual native mesh-shader target owner.");
			Require(!input.spillNormals||!input.opticsEnabled||QualifiesWaterSpillOpticalFragment(input.fragmentWords),"Spill optical fragment lacks its exact full-normal varying.");
			Require(QualifiesWaterSpillMeshShader(input.meshWords,input.spillNormals),"Water spill normal descriptor family differs from actual mesh SPIR-V.");
			Require(QualifiesOceanShapeShader(input.fragmentWords,input.oceanFamily),"Water fragment Ocean shape family marker differs from actual SPIR-V.");
			Require(WaterOpticalBindingMask(input.fragmentWords)==(input.opticsEnabled?63u:3u),"Water fragment descriptor family differs from the qualified optical configuration.");
			const auto& target=input.target;Require(Hdr(target.color.format) && target.identity.format==VK_FORMAT_R32G32B32A32_UINT
				&& (target.depth.format==VK_FORMAT_D32_SFLOAT || target.depth.format==VK_FORMAT_D16_UNORM)
				&& SameExtent(target.color.extent,target.identity.extent) && SameExtent(target.color.extent,target.depth.extent)
				&& (target.color.samples==VK_SAMPLE_COUNT_1_BIT || target.color.samples==VK_SAMPLE_COUNT_4_BIT)
				&& target.color.samples==target.identity.samples && target.color.samples==target.depth.samples,"Water raster attachments differ from their declared coverage.");
			Require(target.color.image!=target.identity.image && target.color.image!=target.depth.image && target.identity.image!=target.depth.image,"Water raster images alias.");
			QualifyImage(input.physicalDevice,target.color,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);QualifyImage(input.physicalDevice,target.identity,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);QualifyImage(input.physicalDevice,target.depth,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
			VkPhysicalDeviceMeshShaderPropertiesEXT meshLimits{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT};VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};properties.pNext=&meshLimits;vkGetPhysicalDeviceProperties2(input.physicalDevice,&properties);
			Require(meshLimits.maxMeshOutputVertices>=48 && meshLimits.maxMeshOutputPrimitives>=16 && meshLimits.maxMeshWorkGroupInvocations>=16 && meshLimits.maxMeshWorkGroupSize[0]>=16,"Water mesh group exceeds native limits.");
			VkPhysicalDeviceFeatures features{};vkGetPhysicalDeviceFeatures(input.physicalDevice,&features);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			Require(input.visibleDepthNormalRequested==target.visibleDepthNormalAttachments
				&& (input.visibleDepthNormalRequested || !QualifiesWaterVisibleDepthNormalShader(input.fragmentWords,target.color.samples))
				&& (!input.visibleDepthNormalRequested || (!input.rateWitnessRequested && input.opticsEnabled
				&& QualifiesWaterVisibleDepthNormalShader(input.fragmentWords,target.color.samples))),
				"Water depth/normal observer requires its exact five-attachment pass and optical shader family.");
			Require(input.rateWitnessRequested ? (input.rateWitnessDeviceEnabled && features.fragmentStoresAndAtomics
				&& QualifiesWaterRateWitnessShader(input.fragmentWords)) : !MentionsWaterRateWitness(input.fragmentWords),
				"Water rate instrumentation needs explicit enabled-device proof and its exact private fragment ABI.");
#endif
			Require(target.color.samples==VK_SAMPLE_COUNT_1_BIT
				|| (features.sampleRateShading && input.sampleRateShadingEnabled),"Water four-sample raster needs enabled sample shading qualification.");
			auto result=std::make_shared<WaterPassPipeline>();result->device=input.device;result->physical=input.physicalDevice;result->target=target;result->opticsEnabled=input.opticsEnabled;result->spillNormals=input.spillNormals;result->oceanFamily=input.oceanFamily;
			#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			const auto* visibleOptIn=std::getenv("TERRAENGINE_WATER_DEPTH_NORMAL_WITNESS");
			if(visibleOptIn && std::strcmp(visibleOptIn,"1")==0 && TestSupport::WaterNativeTrace::Enabled()
				&& !input.visibleDepthNormalRequested && !input.rateWitnessRequested) {
				result->visibleMesh.assign(input.meshWords.begin(),input.meshWords.end());
				result->visibleFragment.assign(input.fragmentWords.begin(),input.fragmentWords.end());
				result->visibleMeshEnabled=input.meshShaderEnabled;result->visibleSamplesEnabled=input.sampleRateShadingEnabled;result->visibleCache=input.cache;
			}
			const auto* probeRoot=std::getenv("TERRAENGINE_WATER_COMBINED_ROOT");
			if(probeRoot && *probeRoot && TestSupport::WaterNativeTrace::Enabled()) {
				result->probeMesh.assign(input.meshWords.begin(),input.meshWords.end());
				result->probeMeshEnabled=input.meshShaderEnabled;result->probeSamplesEnabled=input.sampleRateShadingEnabled;
			}
#endif
			result->maximumGroups=std::min(meshLimits.maxMeshWorkGroupCount[0],meshLimits.maxMeshWorkGroupTotalCount);result->maximumStorage=properties.properties.limits.maxStorageBufferRange;Require(result->maximumGroups && result->maximumStorage,"Water mesh dispatch/storage limits are absent.");
			result->storageAlignment=std::max<VkDeviceSize>(16, properties.properties.limits.minStorageBufferOffsetAlignment);
			std::array<VkDescriptorSetLayoutBinding,6> storage{};
			for(std::uint32_t i=0;i<4;++i)
				storage[i]={i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_MESH_BIT_EXT|VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
			std::uint32_t storageCount=4;
			if(input.spillNormals)
				storage[storageCount++]={4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_MESH_BIT_EXT,nullptr};
			storage[storageCount++]={5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
			VkDescriptorSetLayoutCreateInfo descriptor{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};descriptor.bindingCount=storageCount;descriptor.pBindings=storage.data();Require(vkCreateDescriptorSetLayout(input.device,&descriptor,nullptr,&result->storageLayout)==VK_SUCCESS,"Water storage layout creation failed.");
			std::vector<VkDescriptorSetLayoutBinding> images{{0,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
			if(input.opticsEnabled){images.push_back({2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});images.push_back({3,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});images.push_back({4,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});images.push_back({5,VK_DESCRIPTOR_TYPE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});}
			descriptor.bindingCount=std::uint32_t(images.size());descriptor.pBindings=images.data();Require(vkCreateDescriptorSetLayout(input.device,&descriptor,nullptr,&result->imageLayout)==VK_SUCCESS,"Water opaque image layout creation failed.");
			std::array<VkDescriptorSetLayout,3> layouts{result->storageLayout,result->imageLayout,VK_NULL_HANDLE};
			std::uint32_t layoutCount=2;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			if(input.rateWitnessRequested) {
				const VkDescriptorSetLayoutBinding witness{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
				VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};info.bindingCount=1;info.pBindings=&witness;
				Require(vkCreateDescriptorSetLayout(input.device,&info,nullptr,&result->rateWitnessLayout)==VK_SUCCESS,"Water rate witness layout creation failed.");
				layouts[2]=result->rateWitnessLayout;layoutCount=3;result->rateWitness=true;
			}
#endif
			const VkPushConstantRange push{VK_SHADER_STAGE_MESH_BIT_EXT,0,sizeof(WaterSurfaceDraw)};VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};layout.setLayoutCount=layoutCount;layout.pSetLayouts=layouts.data();layout.pushConstantRangeCount=1;layout.pPushConstantRanges=&push;Require(vkCreatePipelineLayout(input.device,&layout,nullptr,&result->layout)==VK_SUCCESS,"Water pipeline layout creation failed.");
			mesh=Module(input.device,input.meshWords,5365u);fragment=Module(input.device,input.fragmentWords,4u);
			std::array<VkPipelineShaderStageCreateInfo,2> stages{};stages[0]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};stages[0].stage=VK_SHADER_STAGE_MESH_BIT_EXT;stages[0].module=mesh;stages[0].pName="main";stages[1]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};stages[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;stages[1].module=fragment;stages[1].pName="main";
			VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};viewport.viewportCount=viewport.scissorCount=1;
			VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};raster.polygonMode=VK_POLYGON_MODE_FILL;raster.cullMode=VK_CULL_MODE_NONE;raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;raster.lineWidth=1;
			VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};samples.rasterizationSamples=target.color.samples;samples.sampleShadingEnable=target.color.samples==VK_SAMPLE_COUNT_4_BIT;samples.minSampleShading=1;
			VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};depth.depthTestEnable=depth.depthWriteEnable=VK_TRUE;depth.depthCompareOp=VK_COMPARE_OP_LESS_OR_EQUAL;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			std::array<VkPipelineColorBlendAttachmentState,5> writes{};
#else
			std::array<VkPipelineColorBlendAttachmentState,2> writes{};
#endif
			for(auto& write:writes) write.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
			VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};blend.attachmentCount=2;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			if(input.visibleDepthNormalRequested)blend.attachmentCount=5;
#endif
			blend.pAttachments=writes.data();const std::array dynamic{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};VkPipelineDynamicStateCreateInfo dynamics{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dynamics.dynamicStateCount=2;dynamics.pDynamicStates=dynamic.data();
			VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};pipeline.stageCount=2;pipeline.pStages=stages.data();pipeline.pViewportState=&viewport;pipeline.pRasterizationState=&raster;pipeline.pMultisampleState=&samples;pipeline.pDepthStencilState=&depth;pipeline.pColorBlendState=&blend;pipeline.pDynamicState=&dynamics;pipeline.layout=result->layout;pipeline.renderPass=target.renderPass;
			// Fixed1x1 shading/default KEEP combiners ignore camera rate tiles for
			// this pipeline only. The opaque pipeline and rate image are unchanged.
			Require(vkCreateGraphicsPipelines(input.device,input.cache,1,&pipeline,nullptr,&result->pipeline)==VK_SUCCESS,"Water native mesh pipeline creation failed.");
			vkDestroyShaderModule(input.device,mesh,nullptr);vkDestroyShaderModule(input.device,fragment,nullptr);reason.clear();return result;
		} catch(const std::exception& error) {if(mesh) vkDestroyShaderModule(input.device,mesh,nullptr);if(fragment) vkDestroyShaderModule(input.device,fragment,nullptr);reason=error.what();return {};}
	}

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	std::optional<WaterVisiblePipelineSource> ReadWaterVisiblePipelineSource(std::shared_ptr<const WaterPassPipeline> owner)noexcept
	{
		if(!owner||owner->visibleMesh.empty()||owner->visibleFragment.empty()||owner->target.visibleDepthNormalAttachments)return {};
		WaterVisiblePipelineSource result;result.owner=owner;auto&c=result.configuration;c.physicalDevice=owner->physical;c.device=owner->device;
		c.target=owner->target;c.meshWords=owner->visibleMesh;c.fragmentWords=owner->visibleFragment;c.cache=owner->visibleCache;c.meshShaderEnabled=owner->visibleMeshEnabled;
		c.sampleRateShadingEnabled=owner->visibleSamplesEnabled;c.oceanFamily=owner->oceanFamily;c.opticsEnabled=owner->opticsEnabled;c.spillNormals=owner->spillNormals;return result;
	}
#endif

	// A backing is content-free reusable storage. Every frame still has its own
	// immutable optics request, descriptors, buffers, and recording receipt.
	struct WaterReceiverNormalKey
	{
		VkDevice device{};VmaAllocator allocator{};const void* opaqueOwner{};
		std::uint64_t renderer=0,backend=0,view=0,target=0,scene=0;
		VkImage color{},depth{};VkImageView colorView{},depthView{};
		VkFormat colorFormat{},depthFormat{};std::uint32_t width=0,height=0;
		bool operator==(const WaterReceiverNormalKey&) const = default;
	};
	struct WaterReceiverNormalBacking
	{
		WaterReceiverNormalKey key;std::shared_ptr<const void> opaqueOwner;
		VkImage image{};VmaAllocation allocation{};VkImageView view{};
		~WaterReceiverNormalBacking()
		{
			if(view)vkDestroyImageView(key.device,view,nullptr);
			if(image){vmaDestroyImage(key.allocator,image,allocation);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				waterNormalLiveImages.fetch_sub(1,std::memory_order_relaxed);
#endif
			}
		}
	};
	struct WaterOpticsPipeline
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterPassOwnerObservation activity{WaterPassOwnerKind::OpticsPipeline};
#endif
		VkPhysicalDevice physical{};VkDevice device{};VkPipeline pipeline{};VkPipelineLayout layout{};
		std::array<VkDescriptorSetLayout,3> layouts{};VkSampler fallbackSampler{};
		// Protected Vulkan preparation is serialized by the device owner. A slot
		// is writable only when this pool is its sole strong owner. Recorded,
		// accepted, history and capture frames retain the lease until their real
		// completion/discard boundaries, independently of CPU frame-slot reuse.
		std::array<std::shared_ptr<WaterReceiverNormalBacking>,3> receiverNormals;
		~WaterOpticsPipeline() {
			// Backings do not retain this pipeline, so teardown has no owner cycle.
			receiverNormals = {};
			if(pipeline)vkDestroyPipeline(device,pipeline,nullptr);if(layout)vkDestroyPipelineLayout(device,layout,nullptr);
			for(auto item:layouts)if(item)vkDestroyDescriptorSetLayout(device,item,nullptr);
			if(fallbackSampler)vkDestroySampler(device,fallbackSampler,nullptr);
		}
	};
	struct WaterSurfaceOpticsResources
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterPassOwnerObservation activity{WaterPassOwnerKind::OpticsResources};
#endif
		struct Buffer {VkBuffer buffer{};VmaAllocation allocation{};VkDeviceSize bytes=0;};
		VmaAllocator allocator{};std::shared_ptr<WaterOpticsPipeline> pipeline;WaterSurfaceOpticsRequest source;
		std::vector<std::shared_ptr<const OceanNativeShape>> oceanAdmissions;
		std::array<Buffer,2> buffers{};VkImage normal{};VkImageView normalView{};
		std::shared_ptr<WaterReceiverNormalBacking> normalBacking;
		VkDescriptorPool pool{};std::array<VkDescriptorSet,3> sets{};
		// This is only a recording fact, never accepted/submitted/completed proof.
		// The parent command ledger owns the entire frame through the real fence.
		mutable VkCommandBuffer recordedCommand=VK_NULL_HANDLE;
		~WaterSurfaceOpticsResources() {
			if(pool)vkDestroyDescriptorPool(pipeline->device,pool,nullptr);
			for(auto& b:buffers)if(b.buffer)vmaDestroyBuffer(allocator,b.buffer,b.allocation);
		}
	};
	std::shared_ptr<WaterOpticsPipeline> PrepareWaterOpticsPipeline(VkPhysicalDevice physical,VkDevice device,
		std::span<const std::uint32_t> words,std::string& reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		ObserveWaterPrepare(WaterPassPrepareKind::OpticsPipeline);
#endif
		VkShaderModule module{};
		try {
			Require(physical&&device,"Water optics needs the actual protected Vulkan device.");
			auto out=std::make_shared<WaterOpticsPipeline>();out->physical=physical;out->device=device;
			const std::array<VkDescriptorSetLayoutBinding,3> bindings{{
				{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
				{1,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
				{0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}}};
			for(std::size_t i=0;i<3;++i){VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};ci.bindingCount=1;ci.pBindings=&bindings[i];Require(vkCreateDescriptorSetLayout(device,&ci,nullptr,&out->layouts[i])==VK_SUCCESS,"Water receiver-normal descriptor layout failed.");}
			VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};li.setLayoutCount=3;li.pSetLayouts=out->layouts.data();Require(vkCreatePipelineLayout(device,&li,nullptr,&out->layout)==VK_SUCCESS,"Water receiver-normal pipeline layout failed.");
			module=Module(device,words,5u);VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};ci.layout=out->layout;
			ci.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;ci.stage.module=module;ci.stage.pName="main";
			Require(vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&ci,nullptr,&out->pipeline)==VK_SUCCESS,"Water receiver-normal native pipeline failed.");
			VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};si.magFilter=si.minFilter=VK_FILTER_LINEAR;si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR;
			si.addressModeU=VK_SAMPLER_ADDRESS_MODE_REPEAT;si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;si.maxLod=VK_LOD_CLAMP_NONE;
			Require(vkCreateSampler(device,&si,nullptr,&out->fallbackSampler)==VK_SUCCESS,"Water optics fallback descriptor sampler failed.");
			vkDestroyShaderModule(device,module,nullptr);reason.clear();return out;
		}catch(const std::exception& e){if(module)vkDestroyShaderModule(device,module,nullptr);reason=e.what();return {};}
	}
	std::shared_ptr<WaterSurfaceOpticsResources> PrepareWaterSurfaceOptics(VmaAllocator allocator,
		std::shared_ptr<WaterOpticsPipeline> pipeline,const WaterSurfaceOpticsRequest& in,std::string& reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		ObserveWaterPrepare(WaterPassPrepareKind::OpticsResources);
#endif
		try {
			Require(allocator&&pipeline&&in.upload&&in.upload->publication.current&&in.opaqueOwner,"Water surface optics lacks retained immutable input owners.");
			const auto& u=*in.upload;const auto& lighting=in.lighting;const auto& color=in.opaqueColor;const auto& depth=in.opaqueDepth;
			Require(!u.bodies.empty()&&u.bodies.size()<=1'048'576&&u.bodies.size()==u.preparedBodyRows.size()&&u.bodies.size()==in.controls.size(),"Water optics rows do not match the packed surface draw.");
			Require(u.token.frameId&&color.producedFrameId==u.token.frameId&&depth.producedFrameId==u.token.frameId&&color.producedViewId==u.token.viewId&&depth.producedViewId==u.token.viewId
				&&color.samples==VK_SAMPLE_COUNT_1_BIT&&depth.samples==VK_SAMPLE_COUNT_1_BIT&&color.extent.width==u.view.extents[0]&&color.extent.height==u.view.extents[1]
				&&SameExtent(color.extent,depth.extent)&&Hdr(color.format)&&Depth(depth.format)
				&&color.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL&&(depth.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL||depth.layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL),"Water optics immutable inputs differ from the exact camera frame.");
			QualifyImage(pipeline->physical,color,VK_IMAGE_USAGE_SAMPLED_BIT);QualifyImage(pipeline->physical,depth,VK_IMAGE_USAGE_SAMPLED_BIT);
			const auto finite=[](glm::vec3 a){return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z);};
			Require(finite(lighting.cameraLocal)&&finite(lighting.incomingSunDirection)&&finite(lighting.sunRadiance)&&finite(lighting.horizon)&&finite(lighting.zenith)&&finite(lighting.ground)&&finite(lighting.skySunDirection)
				&&std::isfinite(lighting.sunStrength)&&lighting.sunStrength>=0&&glm::all(glm::greaterThanEqual(lighting.sunRadiance,glm::vec3(0)))
				&&std::isfinite(lighting.skyIntensity)&&lighting.skyIntensity>=0&&std::isfinite(lighting.skyExposure)&&lighting.skyExposure>=0&&lighting.skyExposure<=16&&std::isfinite(lighting.skyRotationRadians)
				&&std::isfinite(lighting.maximumRayMetres)&&lighting.maximumRayMetres>0&&lighting.maximumRayMetres<=10000
				&&lighting.reflectionSteps>0&&lighting.reflectionSteps<=64&&lighting.refractionSteps>0&&lighting.refractionSteps<=64,"Water optics lighting/ray controls are invalid.");
			Require(lighting.sunStrength==0||glm::dot(lighting.incomingSunDirection,lighting.incomingSunDirection)>.99f,"Water optics incoming sun direction is not normalized.");
			Require(!lighting.skyContribution||std::abs(glm::dot(lighting.skySunDirection,lighting.skySunDirection)-1)<.001f,"Water optics sky direction is not normalized.");
			if(lighting.environment.image){Require(lighting.environmentOwner&&lighting.environmentSampler&&lighting.environment.view&&lighting.environment.samples==VK_SAMPLE_COUNT_1_BIT
				&&lighting.environment.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,"Water optics sky texture has no exact resident owner.");QualifyImage(pipeline->physical,lighting.environment,VK_IMAGE_USAGE_SAMPLED_BIT);}
			struct alignas(16) OpticalHeader {WaterDraft::Float4 camera,sun,radiance,horizon,zenith,ground,skySun;WaterDraft::UInt4 offsets,options;};
			struct alignas(16) OpticalBody {WaterDraft::Float4 response,underwater,level;WaterDraft::UInt4 edges;};
			static_assert(sizeof(OpticalHeader)==144&&sizeof(OpticalBody)==64);
			std::vector<OpticalBody> bodies;std::vector<WaterDraft::Float4> edges;
			bool needsReceiverNormals = false;
			std::vector<std::shared_ptr<const OceanNativeShape>> oceanAdmissions;
			for(std::size_t i=0;i<u.bodies.size();++i){const auto& b=u.preparedBodyRows[i];const auto& controls=in.controls[i];
				Require(b&&b->enabled&&std::find(u.publication.current->bodies.begin(),u.publication.current->bodies.end(),b)!=u.publication.current->bodies.end()
					&&ValidateWaterOpticsControls(controls,reason),"Water optics body owner/controls are stale.");
				// Geometry and transmission keep their accepted inputs when
				// independent appearance quality gates suppress optional work.
				const float reflection = b->quality.reflectionEnabled ? controls.reflectionStrength : 0.0f;
				const float caustics = b->quality.causticsEnabled ? controls.causticsStrength : 0.0f;
				needsReceiverNormals |= caustics > 0.0f;
				if(b->outdoor&&b->outdoor->preset==Water::WaterPreset::Ocean){
					Require(i<u.renderedRows.size()&&u.renderedRows[i].body==b&&u.renderedRows[i].oceanGeometry,"Ocean optics has no exact rendered geometry row.");
					const auto& geometry=*u.renderedRows[i].oceanGeometry;
					Require(geometry.state==u.publication.current&&geometry.body==b&&geometry.topology&&geometry.reference.canonicalOrigin==u.currentReference&&geometry.reference.frameId==u.token.frameId&&geometry.reference.viewId==u.token.viewId,"Ocean optics geometry belongs to another publication/view.");
					const double extent=geometry.topology->rootExtentUnits*geometry.topology->settings.finestCellMetres;
					const double envelope=b->outdoor->waveField?b->outdoor->waveField->maximumDisplacementMetres:0;
					double coordinateBound=std::max({1.0,std::abs(double(lighting.cameraLocal.x)),std::abs(double(lighting.cameraLocal.y)),std::abs(double(lighting.cameraLocal.z)),std::abs(double(geometry.localGeometryOrigin.x)),std::abs(double(geometry.localGeometryOrigin.z)),std::abs(double(geometry.localGeometryOrigin.x)+extent),std::abs(double(geometry.localGeometryOrigin.z)+extent),std::abs(double(geometry.localGeometryOrigin.y))+envelope});
					const float coordinateScale=float(coordinateBound);coordinateBound+=2*(double(std::nextafter(coordinateScale,std::numeric_limits<float>::infinity()))-coordinateScale);
					const double segmentBound=std::max({double(lighting.maximumRayMetres),8.0*controls.visibilityMetres,2*std::sqrt(3.0)*coordinateBound});
					const auto prepared=PrepareOceanSurfaceShape(u.publication.current,b,u.currentReference,segmentBound,coordinateBound);
					Require(prepared.Succeeded(),(std::string("Ocean optics shape rejected: ")+OceanShapeReasonText(prepared.reason)).c_str());
					const auto& shape=*prepared.shape;
					Require(in.oceanFamily==OceanShapeMode::RectangleUnion||(in.oceanFamily==OceanShapeMode::Unbounded&&shape.mode==OceanShapeMode::Unbounded),"Ocean optics needs its actual qualified shader shape family.");
					const auto& gpu=u.bodies[i];for(std::size_t axis=0;axis<3;++axis)Require(gpu.currentOriginLocal[axis]==geometry.localGeometryOrigin[axis],"Ocean optical compact row aliases another geometry origin.");
					Require(gpu.scatterAndOpacity==WaterDraft::Float4{controls.surfaceColorLinear.x,controls.surfaceColorLinear.y,controls.surfaceColorLinear.z,controls.surfaceOpacity}&&gpu.absorptionAndIor==WaterDraft::Float4{controls.absorptionPerMetre.x,controls.absorptionPerMetre.y,controls.absorptionPerMetre.z,controls.indexOfRefraction},"Ocean optical appearance differs from its actual upload.");
					OpticalBody row{{controls.smoothness,reflection,controls.refractionStrength,caustics},{controls.underwaterColorLinear.x,controls.underwaterColorLinear.y,controls.underwaterColorLinear.z,controls.visibilityMetres},{shape.seaLocalY,shape.seaLocalY-shape.bottomLocalY,shape.bottomLocalY,.05f},{std::uint32_t(edges.size()),std::uint32_t(shape.rectangles.size()),std::uint32_t(shape.mode),0}};
					edges.insert(edges.end(),shape.rectangles.begin(),shape.rectangles.end());oceanAdmissions.push_back(prepared.shape);bodies.push_back(row);continue;
				}
				Require(bool(b->boundary),"Finite Water optics has no boundary.");
				const auto origin=Scene::LocalizeWorldPosition(b->boundary->waterlineOrigin,u.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				Require(origin.Succeeded(),"Water optics body cannot localize to the captured frame reference.");
				const auto& gpu=u.bodies[i];for(std::size_t axis=0;axis<3;++axis)Require(std::abs(float(origin.offsetMetres[axis])-gpu.currentOriginLocal[axis])<.0001f,"Water optics body row aliases another packed patch.");
				Require(gpu.scatterAndOpacity==WaterDraft::Float4{controls.surfaceColorLinear.x,controls.surfaceColorLinear.y,controls.surfaceColorLinear.z,controls.surfaceOpacity}
					&&gpu.absorptionAndIor==WaterDraft::Float4{controls.absorptionPerMetre.x,controls.absorptionPerMetre.y,controls.absorptionPerMetre.z,controls.indexOfRefraction},"Water optics base appearance differs from the retained surface upload.");
				OpticalBody row{{controls.smoothness,reflection,controls.refractionStrength,caustics},
					{controls.underwaterColorLinear.x,controls.underwaterColorLinear.y,controls.underwaterColorLinear.z,controls.visibilityMetres},
					{float(origin.offsetMetres.y),float(b->boundary->bottomDepthMetres),0,.05f},{std::uint32_t(edges.size()),0,0,0}};
				const auto addRing=[&](const Water::WaterRing& ring,bool hole){double area=0;Require(ring.vertices.size()>=3,"Water optics ring is incomplete.");for(std::size_t n=0;n<ring.vertices.size();++n){const auto a=ring.vertices[n],z=ring.vertices[(n+1)%ring.vertices.size()];area+=a.x*z.y-a.y*z.x;}
					Require(std::isfinite(area)&&area!=0,"Water optics ring orientation is invalid.");const bool reverse=(area<0)!=hole;
					for(std::size_t n=0;n<ring.vertices.size();++n){auto a=ring.vertices[n],z=ring.vertices[(n+1)%ring.vertices.size()];if(reverse)std::swap(a,z);edges.push_back({float(a.x+origin.offsetMetres.x),float(a.y+origin.offsetMetres.z),float(z.x+origin.offsetMetres.x),float(z.y+origin.offsetMetres.z)});}};
				addRing(b->boundary->outer,false);for(const auto& hole:b->boundary->cutouts)addRing(hole,true);row.edges[1]=std::uint32_t(edges.size())-row.edges[0];bodies.push_back(row);
			}
			Require(edges.size()<=1'048'576,"Water optics edge packet exceeds its bounded native budget.");
			OpticalHeader header{{lighting.cameraLocal.x,lighting.cameraLocal.y,lighting.cameraLocal.z,lighting.maximumRayMetres},
				{lighting.incomingSunDirection.x,lighting.incomingSunDirection.y,lighting.incomingSunDirection.z,lighting.sunStrength},
				{lighting.sunRadiance.x,lighting.sunRadiance.y,lighting.sunRadiance.z,0},{lighting.horizon.x,lighting.horizon.y,lighting.horizon.z,lighting.skyIntensity},
				{lighting.zenith.x,lighting.zenith.y,lighting.zenith.z,lighting.skyExposure},{lighting.ground.x,lighting.ground.y,lighting.ground.z,lighting.skyRotationRadians},
				{lighting.skySunDirection.x,lighting.skySunDirection.y,lighting.skySunDirection.z,0},
				{std::uint32_t(bodies.size()),144,std::uint32_t(144+bodies.size()*64),std::uint32_t(edges.size())},
				{lighting.reflectionSteps,lighting.refractionSteps,(lighting.environment.image?1u:0u)|(lighting.skyContribution?2u:0u)|(lighting.forceBlackSky?4u:0u),1}};
			std::vector<std::byte> packet(sizeof(header)+bodies.size()*sizeof(OpticalBody)+edges.size()*sizeof(WaterDraft::Float4));
			std::memcpy(packet.data(),&header,sizeof(header));std::memcpy(packet.data()+header.offsets[1],bodies.data(),bodies.size()*sizeof(OpticalBody));std::memcpy(packet.data()+header.offsets[2],edges.data(),edges.size()*sizeof(WaterDraft::Float4));
			auto out=std::make_shared<WaterSurfaceOpticsResources>();out->allocator=allocator;out->pipeline=std::move(pipeline);out->source=in;out->oceanAdmissions=std::move(oceanAdmissions);
			VkPhysicalDeviceProperties properties{};vkGetPhysicalDeviceProperties(out->pipeline->physical,&properties);
			const auto write=[&](std::size_t n,const void* data,std::size_t bytes){Require(bytes&&bytes<=properties.limits.maxStorageBufferRange,"Water optics packet exceeds native storage limits.");auto& b=out->buffers[n];b.bytes=bytes;
				VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};ci.size=bytes;ci.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;VmaAllocationCreateInfo ai{};ai.usage=VMA_MEMORY_USAGE_AUTO;ai.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT;ai.requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
				VmaAllocationInfo mapped{};Require(vmaCreateBuffer(allocator,&ci,&ai,&b.buffer,&b.allocation,&mapped)==VK_SUCCESS&&mapped.pMappedData,"Water optics immutable buffer allocation failed.");std::memcpy(mapped.pMappedData,data,bytes);Require(vmaFlushAllocation(allocator,b.allocation,0,bytes)==VK_SUCCESS,"Water optics immutable buffer flush failed.");};
			write(1, packet.data(), packet.size());
			// Without caustics the fragment branch never samples receiver
			// normals. Keep a valid dummy descriptor using retained depth.
			if (!needsReceiverNormals)
			{
				reason.clear();
				return out;
			}
			write(0, &u.view, sizeof(u.view));
			VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};image.imageType=VK_IMAGE_TYPE_2D;image.format=VK_FORMAT_R32G32B32A32_SFLOAT;image.extent={color.extent.width,color.extent.height,1};image.mipLevels=image.arrayLayers=1;image.samples=VK_SAMPLE_COUNT_1_BIT;image.tiling=VK_IMAGE_TILING_OPTIMAL;image.usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT;
			VkImageFormatProperties supported{};Require(vkGetPhysicalDeviceImageFormatProperties(out->pipeline->physical,image.format,image.imageType,image.tiling,image.usage,0,&supported)==VK_SUCCESS
				&&image.extent.width<=supported.maxExtent.width&&image.extent.height<=supported.maxExtent.height,"Water receiver-normal image tuple is unsupported.");
			const WaterReceiverNormalKey key{out->pipeline->device,allocator,in.opaqueOwner.get(),
				u.token.rendererGeneration,u.token.backendGeneration,u.token.viewId,u.token.targetGeneration,
				u.publication.current->sceneGeneration,color.image,depth.image,color.view,depth.view,
				color.format,depth.format,color.extent.width,color.extent.height};
			auto& cache=out->pipeline->receiverNormals;
			std::size_t available=cache.size();
			for(std::size_t i=0;i<cache.size();++i)
			{
				if(!cache[i]){if(available==cache.size())available=i;continue;}
				if(cache[i].use_count()!=1)continue;
				if(cache[i]->key==key)
				{
					out->normalBacking=cache[i];
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
					waterNormalReuses.fetch_add(1,std::memory_order_relaxed);
#endif
					break;
				}
				if(available==cache.size())available=i;
			}
			if(!out->normalBacking)
			{
				// Prepare a complete private candidate before replacing any free
				// cache slot. Borrowed slots are never overwritten, even on resize.
				auto backing=std::make_shared<WaterReceiverNormalBacking>();backing->key=key;backing->opaqueOwner=in.opaqueOwner;
				VmaAllocationCreateInfo memory{};memory.usage=VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
				Require(vmaCreateImage(allocator,&image,&memory,&backing->image,&backing->allocation,nullptr)==VK_SUCCESS,"Water receiver-normal image allocation failed.");
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				waterNormalAllocations.fetch_add(1,std::memory_order_relaxed);waterNormalLiveImages.fetch_add(1,std::memory_order_relaxed);
#endif
				VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=backing->image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=image.format;vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
				Require(vkCreateImageView(out->pipeline->device,&vi,nullptr,&backing->view)==VK_SUCCESS,"Water receiver-normal view failed.");
				if(available<cache.size())cache[available]=backing;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
				else waterNormalFallbacks.fetch_add(1,std::memory_order_relaxed);
#endif
				// All slots may be retained by real accepted/history/capture users.
				// Preserve rendering with the previous uncached allocation behavior.
				out->normalBacking=std::move(backing);
			}
			out->normal=out->normalBacking->image;out->normalView=out->normalBacking->view;
			const std::array<VkDescriptorPoolSize,3> sizes{{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1}}};VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pi.maxSets=3;pi.poolSizeCount=3;pi.pPoolSizes=sizes.data();Require(vkCreateDescriptorPool(out->pipeline->device,&pi,nullptr,&out->pool)==VK_SUCCESS,"Water optics compute descriptor pool failed.");
			VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};ai.descriptorPool=out->pool;ai.descriptorSetCount=3;ai.pSetLayouts=out->pipeline->layouts.data();Require(vkAllocateDescriptorSets(out->pipeline->device,&ai,out->sets.data())==VK_SUCCESS,"Water optics compute descriptor allocation failed.");
			const VkDescriptorBufferInfo buffer{out->buffers[0].buffer,0,out->buffers[0].bytes};const std::array<VkDescriptorImageInfo,2> images{{{VK_NULL_HANDLE,depth.view,depth.layout},{VK_NULL_HANDLE,out->normalView,VK_IMAGE_LAYOUT_GENERAL}}};std::array<VkWriteDescriptorSet,3> writes{};
			for(std::size_t i=0;i<3;++i){auto& w=writes[i];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=out->sets[i];w.dstBinding=i==1?1:0;w.descriptorCount=1;w.descriptorType=sizes[i].type;if(i==0)w.pBufferInfo=&buffer;else w.pImageInfo=&images[i-1];}
			vkUpdateDescriptorSets(out->pipeline->device,3,writes.data(),0,nullptr);reason.clear();return out;
		}catch(const std::exception& e){reason=e.what();return {};}
	}
	std::span<const std::shared_ptr<const OceanNativeShape>> ReadWaterOceanOpticalAdmissions(const WaterSurfaceOpticsResources& owner) noexcept {return owner.oceanAdmissions;}
	bool RecordWaterOpticsPreparation(VkCommandBuffer command,std::shared_ptr<const WaterSurfaceOpticsResources> frame,const WaterFrameToken& token) noexcept
	{
		if(!command||!frame||frame->source.upload->token!=token||frame->recordedCommand)return false;
		if (!frame->normal)
		{
			frame->recordedCommand = command;
			return true;
		}
		// A uniquely leased private image is wholly written, then sampled only.
		// No input/raster attachment is transitioned or rewritten by this helper.
		VkImageMemoryBarrier input{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};input.oldLayout=input.newLayout=frame->source.opaqueDepth.layout;
		input.srcQueueFamilyIndex=input.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;input.image=frame->source.opaqueDepth.image;input.subresourceRange={VkImageAspectFlags(frame->source.opaqueDepth.format!=VK_FORMAT_R32_SFLOAT?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT),0,1,0,1};
		input.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;input.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,1,&input);
		VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
		barrier.image=frame->normal;barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};barrier.srcAccessMask=VK_ACCESS_SHADER_READ_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
		// Discard old contents while ordering any prior queue reads. A CPU slot
		// number alone never authorizes reuse; the exclusive backing lease does.
		vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
		vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,frame->pipeline->pipeline);vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,frame->pipeline->layout,0,3,frame->sets.data(),0,nullptr);
		const auto extent=frame->source.opaqueDepth.extent;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		waterComputeCommands.fetch_add(1,std::memory_order_relaxed);
#endif
		vkCmdDispatch(command,(extent.width+7)/8,(extent.height+7)/8,1);
		barrier.oldLayout=VK_IMAGE_LAYOUT_GENERAL;barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
		frame->recordedCommand=command;return true;
	}

	struct WaterFrameResources
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterPassOwnerObservation activity{WaterPassOwnerKind::SurfaceFrame};
#endif
		VmaAllocator allocator{};std::shared_ptr<WaterPassPipeline> pipeline;
		std::shared_ptr<MotionRasterPipeline> motion;
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		std::shared_ptr<TestSupport::WaterVisible::NativeStage> visibleStage;
		mutable std::shared_ptr<TerraEngine::TestSupport::GameViewRateWitnessGpu> rateWitness;
		mutable std::shared_ptr<WaterPassPipeline> ratePipeline;
		mutable std::optional<TestSupport::RateWitnessRecording> rateRecording;
		mutable std::optional<TestSupport::RateWitnessSubmission> rateSubmission;
		mutable nlohmann::json rateProof;
		mutable bool rateEnded=false,rateReported=false;
		// Preserve independent edge observation and completion ownership.
		mutable std::shared_ptr<TestSupport::WaterEdge::Owner> edgeProbe;
		mutable std::optional<TestSupport::WaterEdge::Submission> edgeSubmission;
#endif
		std::shared_ptr<const WaterSurfaceUpload> upload;std::shared_ptr<const void> opaqueOwner;
		std::shared_ptr<const WaterSurfaceOpticsResources> optics;
		VkBuffer storage{};
		VmaAllocation storageAllocation{};
		std::array<VkDescriptorBufferInfo,6> buffers{};
		VkDescriptorPool descriptors{};std::array<VkDescriptorSet,2> sets{};
		~WaterFrameResources() {
			// The parent must retain this strong owner through actual submit/fence
			// completion, including abandoned recordings and accepted prefixes.
			if(descriptors) vkDestroyDescriptorPool(pipeline->device,descriptors,nullptr);
			if(storage) vmaDestroyBuffer(allocator,storage,storageAllocation);
		}
	};
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
	void AttachWaterVisibleStage(WaterFrameResources&f,std::shared_ptr<TestSupport::WaterVisible::NativeStage>s)noexcept
	{f.visibleStage=std::move(s);}
	std::shared_ptr<TestSupport::WaterVisible::NativeStage> ReadWaterVisibleStage(const WaterFrameResources&f)noexcept
	{return f.visibleStage;}
#endif

	WaterHistorySourceBuffers ReadWaterHistorySourceBuffers(std::shared_ptr<const WaterFrameResources> frame) noexcept
	{
		if(!frame||!frame->pipeline||!frame->upload)return {};
		WaterHistorySourceBuffers result;result.upload=frame->upload;result.target=frame->pipeline->target;
		for(std::size_t i=0;i<4;++i)
			result.buffers[i]={frame->buffers[i].buffer,frame->buffers[i].range,frame->buffers[i].offset};
		result.foamGrid={frame->buffers[5].buffer,frame->buffers[5].range,frame->buffers[5].offset};
		result.owner=std::move(frame);return result;
	}

	std::shared_ptr<WaterFrameResources> PrepareWaterFrameResources(VmaAllocator allocator,
		std::shared_ptr<WaterPassPipeline> pipeline,std::shared_ptr<const WaterSurfaceUpload> upload,
		const WaterBorrowedImage& color,const WaterBorrowedImage& depth,std::shared_ptr<const void> opaqueOwner,std::string& reason,
		std::shared_ptr<MotionRasterPipeline> motion, std::shared_ptr<const WaterSurfaceOpticsResources> optics
	)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		ObserveWaterPrepare(WaterPassPrepareKind::SurfaceFrame);
#endif
		try {
			Require(allocator && pipeline && upload && opaqueOwner && !upload->triangles.empty() && !upload->vertices.empty() && !upload->bodies.empty(),"Water frame resources require actual visible retained triangles.");
			Require(upload->token.targetGeneration==pipeline->target.targetGeneration && upload->token.frameId
				&& upload->token.rendererGeneration==pipeline->target.rendererGeneration && upload->token.backendGeneration==pipeline->target.backendGeneration
				&& upload->token.viewId==pipeline->target.viewId && color.producedViewId==upload->token.viewId && depth.producedViewId==upload->token.viewId
				&& color.producedFrameId==upload->token.frameId && depth.producedFrameId==upload->token.frameId,"Water opaque inputs are not from this exact camera frame/target.");
			Require(upload->triangles.size()<=std::numeric_limits<std::uint32_t>::max() && upload->vertices.size()<=std::numeric_limits<std::uint32_t>::max()
				&& upload->bodies.size()<=std::numeric_limits<std::uint32_t>::max(),"Water immutable upload exceeds uint32 draw addressing.");
			Require(Hdr(color.format) && Depth(depth.format) && color.samples==VK_SAMPLE_COUNT_1_BIT && depth.samples==VK_SAMPLE_COUNT_1_BIT
				&& SameExtent(color.extent,pipeline->target.color.extent) && SameExtent(color.extent,depth.extent)
				&& color.extent.width==upload->view.extents[0] && color.extent.height==upload->view.extents[1],"Water immutable opaque inputs have the wrong raster extent/sample count.");
			Require(color.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && (depth.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || depth.layout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL),"Water opaque inputs have no declared read-only state.");
			for(const auto& image:{pipeline->target.color,pipeline->target.identity,pipeline->target.depth})
				Require(image.image!=color.image && image.image!=depth.image,"Water cannot sample a raster attachment it writes.");
			Require(color.image!=depth.image,"Water opaque HDR and depth inputs alias.");QualifyImage(pipeline->physical,color,VK_IMAGE_USAGE_SAMPLED_BIT);QualifyImage(pipeline->physical,depth,VK_IMAGE_USAGE_SAMPLED_BIT);
			
			Require(pipeline->spillNormals==!upload->spillNormals.empty()&&(!pipeline->spillNormals||upload->spillNormals.size()==upload->vertices.size()),"Water spill sidecar and native pipeline family disagree.");
			for(const auto& row:upload->renderedRows)if(row.spillGeometry)Require(row.spillGeometry->key.samples==std::uint32_t(pipeline->target.color.samples),"Water spill source sample key differs from native raster coverage.");
			Require(pipeline->opticsEnabled==bool(optics),"Water optical resources and active fragment/layout family disagree.");
			if(optics)Require(optics->source.oceanFamily==pipeline->oceanFamily&&optics->pipeline->device==pipeline->device&&optics->source.upload==upload&&optics->source.opaqueColor.image==color.image&&optics->source.opaqueDepth.image==depth.image,"Water optics belongs to another immutable surface/opaque source.");
			auto result=std::make_shared<WaterFrameResources>();result->allocator=allocator;result->pipeline=std::move(pipeline);result->upload=std::move(upload);result->opaqueOwner=std::move(opaqueOwner);result->motion=std::move(motion);result->optics=std::move(optics);

			const auto& surface=*result->upload;
			constexpr std::uint32_t emptyGrid=0;
			const void* sources[]{&surface.view,surface.vertices.data(),surface.triangles.data(),surface.bodies.data(),
				surface.spillNormals.data(),surface.foamGridWords.empty() ? &emptyGrid : surface.foamGridWords.data()};
			const VkDeviceSize sliceSizes[]{
				sizeof(WaterViewGpu), surface.vertices.size()*sizeof(WaterVertexGpu),
				surface.triangles.size()*sizeof(WaterTriangleGpu), surface.bodies.size()*sizeof(WaterBodyGpu),
				surface.spillNormals.size()*sizeof(WaterDraft::Float4),
				std::max<std::size_t>(1,surface.foamGridWords.size())*sizeof(std::uint32_t)};
			// Keep each descriptor's original range but allocate and flush
			// their slices together. The native frame fence owns the whole block.
			VkDeviceSize totalBytes=0;
			const auto alignment=result->pipeline->storageAlignment;
			for (std::size_t i=0;i<result->buffers.size();++i)
			{
				if (!sliceSizes[i]) continue;
				Require(sliceSizes[i]<=result->pipeline->maximumStorage,"Water immutable upload exceeds maxStorageBufferRange.");
				const auto offset=((totalBytes+alignment-1)/alignment)*alignment;
				result->buffers[i].offset=offset;
				result->buffers[i].range=sliceSizes[i];
				totalBytes=offset+sliceSizes[i];
			}
			VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};info.size=totalBytes;info.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
			VmaAllocationCreateInfo allocation{};allocation.usage=VMA_MEMORY_USAGE_AUTO;allocation.requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
			allocation.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT;
			VmaAllocationInfo mapped{};Require(vmaCreateBuffer(allocator,&info,&allocation,&result->storage,&result->storageAllocation,&mapped)==VK_SUCCESS
				&& mapped.pMappedData,"Water immutable upload allocation failed.");
			for (std::size_t i=0;i<result->buffers.size();++i)
			{
				auto& slice=result->buffers[i];
				if (!slice.range) continue;
				slice.buffer=result->storage;
				std::memcpy(static_cast<std::byte*>(mapped.pMappedData)+slice.offset,sources[i],slice.range);
			}
			Require(vmaFlushAllocation(allocator,result->storageAllocation,0,totalBytes)==VK_SUCCESS,"Water immutable upload flush failed.");
			const std::uint32_t storageCount=result->pipeline->spillNormals?6u:5u;
			const bool optical=bool(result->optics);const std::array<VkDescriptorPoolSize,3> sizes{{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,storageCount+(optical?1u:0u)},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,optical?4u:2u},{VK_DESCRIPTOR_TYPE_SAMPLER,1}}};VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=2;pool.poolSizeCount=optical?3u:2u;pool.pPoolSizes=sizes.data();Require(vkCreateDescriptorPool(result->pipeline->device,&pool,nullptr,&result->descriptors)==VK_SUCCESS,"Water private descriptor pool creation failed.");
			const std::array layouts{result->pipeline->storageLayout,result->pipeline->imageLayout};VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocate.descriptorPool=result->descriptors;allocate.descriptorSetCount=2;allocate.pSetLayouts=layouts.data();Require(vkAllocateDescriptorSets(result->pipeline->device,&allocate,result->sets.data())==VK_SUCCESS,"Water private descriptor allocation failed.");
			std::vector<VkWriteDescriptorSet> writes(storageCount+(optical?6u:2u));
			for(std::uint32_t i=0;i<storageCount;++i) {
				const auto binding=i+1==storageCount?5u:i;
				writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
				writes[i].dstSet=result->sets[0];writes[i].dstBinding=binding;writes[i].descriptorCount=1;
				writes[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;writes[i].pBufferInfo=&result->buffers[binding];
			}
			const std::array<VkDescriptorImageInfo,2> imageInfo{{{VK_NULL_HANDLE,color.view,color.layout},{VK_NULL_HANDLE,depth.view,depth.layout}}};
			for(std::uint32_t i=0;i<2;++i) {auto& imageWrite=writes[storageCount+i];imageWrite={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};imageWrite.dstSet=result->sets[1];imageWrite.dstBinding=i;imageWrite.descriptorCount=1;imageWrite.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;imageWrite.pImageInfo=&imageInfo[i];}
			VkDescriptorBufferInfo opticsBuffer{};std::array<VkDescriptorImageInfo,3> opticsImages{};
			if(optical){const auto& o=*result->optics;const auto& lighting=o.source.lighting;opticsBuffer={o.buffers[1].buffer,0,o.buffers[1].bytes};
				// Absent sky uses a valid retained descriptor while the explicit
				// hasContribution/texture flags prevent any fabricated sky sampling.
				opticsImages={VkDescriptorImageInfo{VK_NULL_HANDLE,o.normalView ? o.normalView : o.source.opaqueDepth.view,
					o.normalView ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : o.source.opaqueDepth.layout},
					VkDescriptorImageInfo{VK_NULL_HANDLE,lighting.environment.image?lighting.environment.view:color.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
					VkDescriptorImageInfo{lighting.environment.image?lighting.environmentSampler:o.pipeline->fallbackSampler,VK_NULL_HANDLE,VK_IMAGE_LAYOUT_UNDEFINED}};
				for(std::uint32_t i=0;i<4;++i){auto& w=writes[storageCount+2+i];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=result->sets[1];w.dstBinding=2+i;w.descriptorCount=1;w.descriptorType=i==0?VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:(i==3?VK_DESCRIPTOR_TYPE_SAMPLER:VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);if(i==0)w.pBufferInfo=&opticsBuffer;else w.pImageInfo=&opticsImages[i-1];}
			}
			// Fresh descriptors are never retargeted once a command can borrow them.
			vkUpdateDescriptorSets(result->pipeline->device,static_cast<std::uint32_t>(writes.size()),writes.data(),0,nullptr);reason.clear();return result;
		} catch(const std::exception& error) {reason=error.what();return {};}
	}
	static bool RecordWaterDraw(VkCommandBuffer command,std::shared_ptr<const WaterFrameResources> frame,
		const WaterFrameToken& token,WaterRecordedUse& use,bool motion) noexcept
	{
		use={};if(!command || !frame || !frame->pipeline || frame->upload->token!=token || frame->upload->triangles.empty()) return false;
		if(motion && !frame->motion) return false;
		if(!motion&&frame->optics&&frame->optics->recordedCommand!=command)return false;
		#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		const auto& pipeline=(!motion && frame->ratePipeline) ? *frame->ratePipeline : *frame->pipeline;
#else
		const auto& pipeline=*frame->pipeline;
#endif
		const auto extent=pipeline.target.color.extent;
		const auto layout=motion ? frame->motion->layout : pipeline.layout;
		const auto native=motion ? frame->motion->pipeline : pipeline.pipeline;
		const VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};const VkRect2D scissor{{0,0},extent};
		vkCmdSetViewport(command,0,1,&viewport);vkCmdSetScissor(command,0,1,&scissor);vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,native);
		vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,2,frame->sets.data(),0,nullptr);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		if(!motion && pipeline.rateWitness) {
			if(!frame->rateWitness || !frame->rateWitness->DescriptorSet()) return false;
			const auto descriptor=frame->rateWitness->DescriptorSet();
			vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,2,1,&descriptor,0,nullptr);
		}
#endif
		const auto count=static_cast<std::uint32_t>(frame->upload->triangles.size());std::uint32_t first=0,dispatches=0;
		while(first<count) {
			const auto remaining=count-first;const auto groups=std::min<std::uint64_t>((std::uint64_t(remaining)+15u)/16u,pipeline.maximumGroups);
			const auto triangles=static_cast<std::uint32_t>(std::min<std::uint64_t>(remaining,groups*16u));
			const WaterSurfaceDraw draw{first,triangles,static_cast<std::uint32_t>(frame->upload->bodies.size()),0};
			vkCmdPushConstants(command,layout,VK_SHADER_STAGE_MESH_BIT_EXT,0,sizeof(draw),&draw);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			waterMeshCommands.fetch_add(1,std::memory_order_relaxed);
#endif
			vkCmdDrawMeshTasksEXT(command,static_cast<std::uint32_t>(groups),1,1);first+=triangles;++dispatches;
		}
		#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		use.rateWitnessRecorded=!motion && pipeline.rateWitness && bool(frame->rateWitness);
#endif
		use.identityMode=frame->upload->identityMode;use.owner=std::move(frame);use.command=command;use.token=token;use.meshDispatches=dispatches;use.triangles=count;return true;
	}
	std::shared_ptr<const WaterSurfaceUpload> ReadWaterFrameUpload(const WaterFrameResources& frame) noexcept { return frame.upload; }
	bool RecordWaterSurfaceInsidePass(VkCommandBuffer command,std::shared_ptr<const WaterFrameResources> frame,
		const WaterFrameToken& token,WaterRecordedUse& use) noexcept { return RecordWaterDraw(command,std::move(frame),token,use,false); }
	bool RecordWaterMotionInsidePass(VkCommandBuffer command,std::shared_ptr<const WaterFrameResources> frame,
		const WaterFrameToken& token,WaterRecordedUse& use) noexcept { return RecordWaterDraw(command,std::move(frame),token,use,true); }
	std::shared_ptr<MotionRasterPipeline> PrepareWaterMotionPipeline(const std::shared_ptr<WaterPassPipeline>& surface,
		std::shared_ptr<const MotionRasterTargets> targets,std::span<const std::uint32_t> mesh,
		std::span<const std::uint32_t> fragment,std::string& reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		ObserveWaterPrepare(WaterPassPrepareKind::MotionPipeline);
#endif
		if(!surface || !targets || targets->samples!=surface->target.color.samples
			|| !SameExtent(targets->extent,surface->target.color.extent))
		{ reason="Water motion needs exact matching current coverage and extent."; return {}; }
		MotionRasterPipelineRequest request; request.targets=std::move(targets);
		request.setLayouts={surface->storageLayout,surface->imageLayout,VK_NULL_HANDLE}; request.setLayoutCount=2;
		if(!QualifiesWaterSpillMeshShader(mesh,surface->spillNormals)){reason="Water motion mesh spill descriptor family differs from surface.";return {};}
		request.meshWords=mesh; request.fragmentWords=fragment; request.cullMode=VK_CULL_MODE_NONE;
		const VkPushConstantRange push{VK_SHADER_STAGE_MESH_BIT_EXT,0,sizeof(WaterDraft::WaterSurfaceDraw)};
		request.pushConstants=std::span<const VkPushConstantRange>(&push,1);
		return PrepareMotionRasterPipeline(surface->device,request,reason);
	}

}

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
namespace TerraEngine::TestSupport::WaterEdge
{
	bool ProbeRequested() noexcept
	{
		const auto* plan = WaterNativeTrace::Enabled() ? std::getenv("TERRAENGINE_WATER_EDGE_PIXELS") : nullptr;
		return plan && *plan;
	}

	void RecordProbe(VkPhysicalDevice physical, VkDevice device, VmaAllocator allocator,
		VkCommandBuffer command, const Renderer::Vulkan::WaterFrameResources& frame,
		std::shared_ptr<const Renderer::Vulkan::IndexedMsaa4Resources> coverage, std::uint64_t generation) noexcept
	{
		// Observe sparse frames to keep instrumentation bounded during the
		// test. The independent fixture supplies candidate pixels and extent.
		if (!ProbeRequested() ||
			!frame.upload || !coverage || frame.edgeProbe || frame.upload->token.frameId % 30 != 0) return;
		try
		{
			const auto input = nlohmann::json::parse(std::getenv("TERRAENGINE_WATER_EDGE_PIXELS"));
			// Verify the retained Water draw wrote the same native resources the
			// observer will bind, including both hardware resolve destinations.
			using A = Renderer::Vulkan::IndexedMsaa4Attachments;
			const auto& target = frame.pipeline->target;
			const auto& images = coverage->images;
			if (target.color.image != images[A::Color].image || target.identity.image != images[A::Identity].image ||
				target.depth.image != images[A::Depth].image || target.resolvedColor.image != images[A::ResolvedColor].image ||
				target.resolvedDepth.image != images[A::ResolvedDepth].image) return;
			const auto extent = input.at("extent").get<std::array<std::uint32_t, 2>>();
			if (extent[0] != coverage->extent.width || extent[1] != coverage->extent.height) return;
			const auto& coordinates = input.at("pixels");
			if (!coordinates.is_array() || coordinates.empty() || coordinates.size() > kMaximumPixels) return;
			std::vector<Pixel> pixels;
			for (const auto& coordinate : coordinates)
			{
				const auto point = coordinate.get<std::array<std::uint32_t, 2>>();
				pixels.push_back({point[0], point[1]});
			}
			auto& resources = ResourceManager::Instance();
			const auto bytes = resources.ReadFileBytes(resources.ResolveEngineAssetPath(
				"Shaders/Water/Validation/WaterIdentitySamples.comp.spv"));
			if (bytes.empty() || bytes.size() % sizeof(std::uint32_t) != 0) return;
			std::vector<std::uint32_t> words(bytes.size() / sizeof(std::uint32_t));
			std::memcpy(words.data(), bytes.data(), bytes.size());
			std::string reason;
			const auto token = frame.upload->token;
			auto observer = Prepare({physical, device, allocator, std::move(coverage), token, generation, words, pixels}, reason);
			if (observer && Record(command, observer, token, reason))
				frame.edgeProbe = std::move(observer);
			else
				WaterNativeTrace::Observe("water-sample-probe-unavailable", [&] {
					return nlohmann::json{{"frame", token.frameId}, {"waterTarget", generation}, {"reason", reason}};
				});
		}
		catch (...)
		{
			// A missing optional observation remains unverified.
		}
	}

	bool HasRecordedProbe(const Renderer::Vulkan::WaterFrameResources& frame) noexcept
	{
		return bool(frame.edgeProbe);
	}

	void CoverProbe(const Renderer::Vulkan::WaterFrameResources& frame, VkCommandBuffer command,
		VkFence fence, std::uint64_t useEpoch) noexcept
	{
		if (!frame.edgeProbe || !frame.upload || frame.edgeSubmission) return;
		try
		{
			std::string reason;
			const Submission submission{command, frame.upload->token, fence, useEpoch};
			if (MarkSubmitted(frame.edgeProbe, submission, reason)) frame.edgeSubmission = submission;
		}
		catch (...) {}
	}

	void CompleteProbe(const Renderer::Vulkan::WaterFrameResources& frame, VkFence fence, std::uint64_t useEpoch) noexcept
	{
		if (!frame.edgeSubmission || frame.edgeSubmission->fence != fence ||
			frame.edgeSubmission->submissionSerial != useEpoch) return;
		try
		{
			std::string reason;
			const auto observation = Read(frame.edgeProbe, *frame.edgeSubmission, reason);
			if (!observation) return;
			WaterNativeTrace::Observe("water-samples-completed", [&] {
				const auto& token = observation->submission.token;
				auto pixels = nlohmann::json::array();
				for (const auto& row : observation->pixels)
					pixels.push_back({{"pixel", {row.pixel.x, row.pixel.y}}, {"physicalSamples", row.physicalSamples},
						{"resolved", row.resolved}, {"witnessHeader", row.header}, {"physicalColor", row.physicalColor},
						{"physicalDepth", row.physicalDepth}, {"resolvedColor", row.resolvedColor}, {"resolvedDepth", row.resolvedDepth}});
				return nlohmann::json{
					{"frame", token.frameId}, {"renderer", token.rendererGeneration}, {"backend", token.backendGeneration},
					{"view", token.viewId}, {"sourceTarget", token.targetGeneration}, {"useEpoch", useEpoch},
					{"waterRevision", token.publicationRevision}, {"waterEpoch", token.waterEpoch}, {"waterTick", token.waterTick},
					{"waterTarget", observation->coverageGeneration}, {"standardSampleLocations", bool(observation->standardSampleLocations)},
					{"colorFormat", observation->colorFormat}, {"depthFormat", observation->depthFormat},
					{"subPixelPrecisionBits", observation->subPixelPrecisionBits}, {"pixels", std::move(pixels)}
				};
			});
		}
		catch (...) {}
	}
}
#endif

#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
namespace TerraEngine::TestSupport::WaterFineRate
{
	using namespace Renderer;
	using namespace Renderer::Vulkan;
	namespace
	{
		using namespace Renderer::Vulkan;
		bool Finite(glm::dvec3 v) { return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z); }
		void Need(bool value,const char* text) { if(!value) throw std::runtime_error(text); }
		void Unavailable(std::uint64_t frame,std::string_view reason) noexcept
		{ WaterNativeTrace::Observe("water-fine-rate-unavailable",[&] {return nlohmann::json{{"frame",frame},{"reason",reason}};}); }
	}
	BeginResult BeginProbe(VkCommandBuffer command,const WaterFrameResources& frame,const Input& input) noexcept
	{
		const auto* root=std::getenv("TERRAENGINE_WATER_COMBINED_ROOT");
		if(!root || !*root || !WaterNativeTrace::Enabled() || !frame.upload || frame.upload->token.frameId%30u) return BeginResult::NotRequested;
		const auto token=frame.upload->token;
		try {
			Need(command && !frame.rateWitness && frame.pipeline && input.publication && input.publicationIndex<input.publication->presentationInputs.size(),"Water fine witness has no exact retained view/command.");
			const auto& view=input.publication->presentationInputs[input.publicationIndex];const auto& scope=input.scope;
			Need(input.publication->frameId==token.frameId && input.publication->rendererSessionGeneration==token.rendererGeneration
				&& input.publication->backendResourceGeneration==token.backendGeneration && view.referenceFrame.viewId==token.viewId
				&& view.referenceFrame.canonicalOrigin==frame.upload->currentReference && input.publication->waterPublication.current==frame.upload->publication.current,
				"Water witness source differs from the actual sealed Water frame.");
			Need(view.graphicsSettings && view.graphicsView && view.graphicsCamera && view.graphicsView->lifetimeGeneration && view.output.diagnosticsView==RenderViewType::Game
				&& (view.output.kind==RenderOutputKind::GameView || view.output.kind==RenderOutputKind::MainRuntimeView),"Water fine witness requires normal Game output provenance.");
			GraphicsSettings::GraphicsAAConfiguration aa;
			const auto aaReason=GraphicsSettings::ResolveGraphicsAAConfiguration(view.graphicsSettings->values,aa);
			if(aaReason==GraphicsSettings::GraphicsRequestReason::None && !aa.variableRateShading) return BeginResult::NotRequested;
			const auto rasterSamples = static_cast<std::uint32_t>(frame.pipeline->target.color.samples);
			Need(aaReason==GraphicsSettings::GraphicsRequestReason::None && (rasterSamples==1u || rasterSamples==4u)
				&& aa.sampleCount==rasterSamples && aa.variableRateShading && input.actualRateAttachment && input.opaqueRateGeneration
				&& aa.UsesTemporalResolve()==input.temporalPipelinePrepared && input.deviceObservationEnabled && input.waterTargetGeneration
				&& input.inputColorFrame && input.inputColorFrame<token.frameId,
				"Water fine witness requires the actual qualified raster, VRS owner and enabled device observation.");
			Need(view.graphicsSettings->lifecycle.rendererSessionGeneration==token.rendererGeneration && view.graphicsSettings->lifecycle.backendResourceGeneration==token.backendGeneration,
				"Water fine witness lifecycle is stale.");
			Need(scope.fixtureId=="water-combined-route-v1" && !scope.runNonce.empty() && !scope.bootId.empty() && !scope.caseId.empty()
				&& (scope.hostType=="EditorGameView" || scope.hostType=="ExportedRuntime") && scope.hostManifestSha256.size()==64
				&& scope.waterObjectId!=EMPTY_UUID && !scope.expectedOpaqueObjects.empty() && scope.expectedOpaqueObjects.size()<=16,
				"Original authored Water fixture scope is absent.");
			const auto& surface=*frame.upload->publication.current;std::shared_ptr<const Water::WaterPreparedBody> body;
			std::uint32_t bodyIndex=0;
			for(std::uint32_t i=0;i<surface.bodies.size();++i) if(surface.bodies[i] && surface.bodies[i]->identity.objectId==scope.waterObjectId) {body=surface.bodies[i];bodyIndex=i;break;}
			Need(body && body->boundary && body->boundary->triangles.size()>0 && body->boundary->triangles.size()<=256 && body->componentGeneration,
				"Scoped Water body has no retained checked boundary.");
			const auto identity=Renderer::WaterVisibilityIndex(bodyIndex);
			Need(frame.upload->identityMode==WaterIdentityMode::RequireTypedWater && std::any_of(frame.upload->bodies.begin(),frame.upload->bodies.end(),[&](const auto& row){return row.nativeIdentity[1]==identity && row.nativeIdentity[3]==Renderer::kWaterVisibilitySurfaceTag;}),
				"Scoped Water was not admitted with its typed native identity.");
			const auto origin=Scene::LocalizeWorldPosition(body->boundary->waterlineOrigin,frame.upload->currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			Need(origin.Succeeded(),"Scoped Water origin cannot localize in this view.");
			// Derive from actual retained geometry before GPU pixels exist. Conservative
			// opaque boxes can only remove mask pixels; any unknown source aborts proof.
			const auto resolver=Renderer::MakeRenderViewCommandResolver(*input.publication,input.publicationIndex);
			Need(resolver.Count()==scope.expectedOpaqueObjects.size(),"Opaque fixture membership changed.");
			std::vector<MaskOccluder> boxes;auto sourceProof=nlohmann::json::array();std::vector<UUID> seen;
			for(std::size_t index=0;index<resolver.Count();++index) {
				RenderItemRecord draw;Need(resolver.Resolve(index,draw),"Opaque source command cannot resolve.");
				Need(std::find(scope.expectedOpaqueObjects.begin(),scope.expectedOpaqueObjects.end(),draw.objectId)!=scope.expectedOpaqueObjects.end()
					&& std::find(seen.begin(),seen.end(),draw.objectId)==seen.end() && !draw.animationBinding.HasCpuDeformation() && !draw.HasCompleteGpuAnimation(),"Opaque source identity/animation differs from the static fixture.");seen.push_back(draw.objectId);
				const auto owner=std::find_if(input.meshOwners.begin(),input.meshOwners.end(),[&](const auto& row){return row.meshId==draw.meshId;});
				Need(owner!=input.meshOwners.end() && owner->mesh && owner->mesh->publicationGeneration && !owner->mesh->hasDeformablePayload,"Exact static native mesh owner is unavailable.");
				const auto& mesh=*owner->mesh;const auto vertices=mesh.meshletVertexData.size()/sizeof(VirtualGeometryPackedVertex);
				Need(vertices && vertices<=4096 && mesh.meshletVertexData.size()%sizeof(VirtualGeometryPackedVertex)==0,"Opaque cooked position bounds cannot qualify.");
				MaskOccluder box{draw.objectId, draw.meshId, mesh.publicationGeneration,
					glm::dvec3(std::numeric_limits<double>::infinity()), glm::dvec3(-std::numeric_limits<double>::infinity())};
				for(std::size_t vertex=0;vertex<vertices;++vertex) {
					VirtualGeometryPackedVertex packed{};std::memcpy(&packed,mesh.meshletVertexData.data()+vertex*sizeof(packed),sizeof(packed));
					const auto decoded=DecodeVirtualGeometryPackedPosition(packed);glm::vec4 local(0,0,0,1);
					for(int axis=0;axis<3;++axis) local[axis]=decoded[axis]*mesh.runtimeLayout.quantization.positionScale[axis]+mesh.runtimeLayout.quantization.positionOffset[axis];
					const glm::dvec3 position=glm::dvec3(draw.modelMatrix*local);Need(Finite(position),"Opaque source positions are nonfinite.");box.minimum=glm::min(box.minimum,position);box.maximum=glm::max(box.maximum,position);
				}
				box.minimum-=glm::dvec3(1e-4);box.maximum+=glm::dvec3(1e-4);boxes.push_back(box);
				sourceProof.push_back({{"objectId",ToHexString(draw.objectId)},{"meshId",ToHexString(draw.meshId)},{"meshGeneration",mesh.publicationGeneration},
					{"minimum",{box.minimum.x,box.minimum.y,box.minimum.z}},{"maximum",{box.maximum.x,box.maximum.y,box.maximum.z}}});
			}
			const auto width=frame.upload->view.extents[0],height=frame.upload->view.extents[1];
			Need(width && height && std::uint64_t(width)*height<=1024u*1024u,"Water mask raster extent exceeds bounded probe scope.");
			auto header=GameViewRateWitness::MakeLayout(width,height);Need(bool(header),"Water mask layout cannot qualify.");
			const auto built = BuildWaterFineRateMask({{width,height}, frame.upload->view.inverseCurrentRasterViewProjection,
				frame.upload->view.currentRasterViewProjection, origin.offsetMetres, body->boundary, boxes});
			const auto requestId = ReadManagedGraphicsRequest(*view.graphicsSettings);
			if (!built.inputValid || !built.diagnostics.erodedEligiblePixels)
			{
				// Record the actual rejected geometry once for the current native
				// path so a missing GPU witness can be diagnosed without guessing.
				static thread_local std::array<std::uint64_t,4> lastFailure{};
				const std::array failure{token.backendGeneration, token.viewId, input.waterTargetGeneration, requestId};
				if (lastFailure != failure)
				{
					WaterNativeTrace::Observe("water-fine-rate-mask-unavailable", [&] {
						return nlohmann::json{{"frame",token.frameId},{"backend",token.backendGeneration},{"view",token.viewId},
							{"waterTarget",input.waterTargetGeneration},{"requestId",requestId},{"caseId",scope.caseId},
							{"inputs",DescribeWaterFineRateMask(built)}};
					});
					lastFailure = failure;
				}
				return BeginResult::Unavailable;
			}
			const auto& mask = built.maskWords;
			header->expectedIdentityIndex=identity;header->expectedStatsSlot=input.statsSlot;header->allowedRateMask=1;header->rasterSamples=rasterSamples;
			header->frameIdLow=std::uint32_t(token.frameId);header->frameIdHigh=std::uint32_t(token.frameId>>32u);
			header->requestNonceLow=std::uint32_t(input.waterTargetGeneration);header->requestNonceHigh=std::uint32_t(input.waterTargetGeneration>>32u);
			RateWitnessIdentity native{view.graphicsSettings->lifecycle,*view.graphicsView,token.frameId,view.graphicsSettings->revision,
				input.waterTargetGeneration,input.opaqueRateGeneration,input.inputColorFrame,input.publicationIndex,{width,height}};
			std::string reason;auto witness=GameViewRateWitnessGpu::Create(frame.pipeline->physical,frame.pipeline->device,frame.allocator,*header,mask,native,reason);
			Need(bool(witness),reason.c_str());
			auto& resources=ResourceManager::Instance();const auto bytes=resources.ReadFileBytes(resources.ResolveEngineAssetPath(frame.pipeline->opticsEnabled?"Shaders/Water/Validation/WaterSurfaceOpticsRateWitness.frag.spv":"Shaders/Water/Validation/WaterSurfaceRateWitness.frag.spv"));
			Need(!bytes.empty() && bytes.size()%4u==0,"Installed Water witness shader is unavailable.");std::vector<std::uint32_t> fragment(bytes.size()/4u);std::memcpy(fragment.data(),bytes.data(),bytes.size());
			WaterPipelineRequest request;request.device=frame.pipeline->device;request.physicalDevice=frame.pipeline->physical;request.target=frame.pipeline->target;
			request.meshWords=frame.pipeline->probeMesh;request.fragmentWords=fragment;request.opticsEnabled=frame.pipeline->opticsEnabled;request.spillNormals=frame.pipeline->spillNormals;request.meshShaderEnabled=frame.pipeline->probeMeshEnabled;request.sampleRateShadingEnabled=frame.pipeline->probeSamplesEnabled;
			request.rateWitnessRequested=true;request.rateWitnessDeviceEnabled=input.deviceObservationEnabled;
			auto pipeline=PrepareWaterPassPipeline(request,reason);Need(bool(pipeline),reason.c_str());
			// Everything fallible precedes attachment. Normal Water remains available on
			// observation failure; only this immutable optional surface variant is added.
			auto proof=nlohmann::json{{"fixtureId",scope.fixtureId},{"runNonce",scope.runNonce},{"bootId",scope.bootId},{"hostType",scope.hostType},{"caseId",scope.caseId},
				{"hostManifestSha256",scope.hostManifestSha256},{"waterObjectId",ToHexString(scope.waterObjectId)},{"waterIdentity",identity},
				{"waterEpoch",token.waterEpoch},{"waterTick",token.waterTick},{"waterRevision",token.publicationRevision},{"sourceTarget",token.targetGeneration},
				{"frame",token.frameId},{"renderer",token.rendererGeneration},{"backend",token.backendGeneration},{"view",token.viewId},
				{"frameSlot",token.frameSlot},{"requestId",requestId},
				{"waterTarget",input.waterTargetGeneration},{"settingsRevision",native.settingsRevision},{"publicationIndex",input.publicationIndex},
				{"nativeViewLifetime",native.view.lifetimeGeneration},{"projectGeneration",native.lifecycle.projectGeneration},{"playSessionGeneration",native.lifecycle.playSessionGeneration},
				{"viewType",std::uint32_t(native.view.viewType)},{"outputKind",std::uint32_t(native.view.outputKind)},{"outputId",native.view.outputId},
				{"cameraId",ToHexString(view.graphicsCamera->cameraId)},{"cameraSceneGeneration",view.graphicsCamera->sceneGeneration},
				{"cameraObjectLifetime",view.graphicsCamera->objectLifetimeGeneration},{"cameraComponentGeneration",view.graphicsCamera->componentGeneration},{"cameraBindingGeneration",view.graphicsCamera->bindingGeneration},
				{"opaqueRateGeneration",input.opaqueRateGeneration},{"inputColorFrame",input.inputColorFrame},
				{"rasterExtent",{width,height}},{"rasterSamples",rasterSamples},{"sourceMeshes",std::move(sourceProof)},
				{"projectionFloat32",frame.upload->view.currentRasterViewProjection},{"maskWords",mask},{"erosionRasterPixels",GameViewRateWitness::kMaximumFragmentRadius}};
			auto recording=witness->RecordBegin(command,reason);Need(bool(recording),reason.c_str());
			frame.rateProof=std::move(proof);frame.ratePipeline=std::move(pipeline);frame.rateWitness=std::move(witness);frame.rateRecording=std::move(recording);return BeginResult::Begun;
		} catch(const std::exception& error) {Unavailable(token.frameId,error.what());return BeginResult::Unavailable;} catch(...) {Unavailable(token.frameId,"Water fine observation unavailable.");return BeginResult::Unavailable;}
	}
	void EndProbe(const WaterFrameResources& frame) noexcept
	{
		if(!frame.rateWitness || !frame.rateRecording || frame.rateEnded) return;
		try {std::string reason;frame.rateEnded=frame.rateWitness->RecordEnd(*frame.rateRecording,reason);if(!frame.rateEnded) Unavailable(frame.upload->token.frameId,reason);} catch(...) {}
	}
	void CoverProbe(const WaterFrameResources& frame,VkCommandBuffer command,VkFence fence,std::uint64_t epoch) noexcept
	{
		if(!frame.rateEnded || !frame.rateRecording || !frame.rateWitness || frame.rateSubmission || frame.rateRecording->command!=command) return;
		try {std::string reason;RateWitnessSubmission submission{command,fence,epoch,epoch,frame.upload->token.frameSlot};
			if(frame.rateWitness->MarkSubmitted(*frame.rateRecording,submission,reason)) frame.rateSubmission=submission;
			else Unavailable(frame.upload->token.frameId,reason);
		} catch(...) {}
	}
	void CompleteProbe(const WaterFrameResources& frame,VkFence fence,std::uint64_t epoch) noexcept
	{
		if(!frame.rateSubmission || !frame.rateWitness || frame.rateReported || frame.rateSubmission->fence!=fence || frame.rateSubmission->fenceEpoch!=epoch) return;
		try {RateWitnessResult result;std::string reason;const auto observed=vkGetFenceStatus(frame.pipeline->device,fence);
			if(!frame.rateWitness->ReadCompleted(*frame.rateSubmission,observed,result,reason)) {Unavailable(frame.upload->token.frameId,reason);return;}
			auto row=frame.rateProof;row["eligibleInvocations"]=result.counters.eligibleInvocations;row["coarseInvocations"]=result.counters.coarseInvocations;
			row["invalidRateInvocations"]=result.counters.invalidRateInvocations;row["rateInvocations"]=result.counters.rateInvocations;
			row["histogramValidation"]=std::uint32_t(result.validation);row["positiveFine"]=result.validation==GameViewRateWitness::HistogramValidation::ConsistentFine;
			row["useEpoch"]=epoch;row["histogramRecordingId"]=result.recordingId;row["actualFenceComplete"]=observed==VK_SUCCESS;
			VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};properties.pNext=&id;vkGetPhysicalDeviceProperties2(frame.pipeline->physical,&properties);
			const auto uuid=WaterNativeTrace::EncodeUuid(id.deviceUUID);row["deviceUuid"]=uuid.data();
			WaterNativeTrace::Observe("water-fine-rate-completed",[&]{return row;});frame.rateReported=true;
		} catch(...) {}
	}
}
#endif


// Independent full-view volume ownership: a submerged camera can look away from
// every surface patch. No mesh-upload owner is required for this stage.
namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		struct alignas(16) VolumeViewGpu
		{
			WaterDraft::Matrix4 inverse;
			WaterDraft::Float4 cameraImmersion,topPlane,absorptionVisibility,scatterBottom,limits,footprintOrigin;
			WaterDraft::UInt4 shape;
		};
		static_assert(sizeof(VolumeViewGpu)==176 && offsetof(VolumeViewGpu,shape)==160);
		bool VolumeFinite(glm::vec3 v) {return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
		void VolumeBarrier(VkCommandBuffer cmd,VkImage image,VkImageAspectFlags aspect,WaterImageState before,WaterImageState after)
		{
			VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.oldLayout=before.layout;b.newLayout=after.layout;
			b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=image;b.subresourceRange={aspect,0,1,0,1};
			b.srcAccessMask=before.access;b.dstAccessMask=after.access;
			vkCmdPipelineBarrier(cmd,before.stages,after.stages,0,0,nullptr,0,nullptr,1,&b);
		}
	}
	bool ValidateWaterOpticsControls(const WaterOpticsControls& v,std::string& reason) noexcept
	{
		const auto rgb=[](glm::vec3 a,float limit) {return VolumeFinite(a)&&glm::all(glm::greaterThanEqual(a,glm::vec3(0)))&&glm::all(glm::lessThanEqual(a,glm::vec3(limit)));};
		const auto range=[](float a,float low,float high) {return std::isfinite(a)&&a>=low&&a<=high;};
		if(!rgb(v.surfaceColorLinear,1)||!rgb(v.underwaterColorLinear,1)||!rgb(v.absorptionPerMetre,64)
			||!range(v.surfaceOpacity,0,1)||!range(v.indexOfRefraction,1,2.5f)||!range(v.smoothness,0,1)
			||!range(v.reflectionStrength,0,1)||!range(v.refractionStrength,0,1)||!range(v.causticsStrength,0,1)||!range(v.visibilityMetres,0.01f,10000))
		{try {reason="Water optics contain a nonfinite or out-of-range authored field.";} catch(...) {}return false;}
		reason.clear();return true;
	}
	// Boundary vertices are immutable and independent of camera rebases. Frames
	// retain this shared GPU owner; weak cache entries never pin retired bodies.
	struct VolumeBoundaryGpu
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterPassOwnerObservation activity{WaterPassOwnerKind::VolumeBoundary};
#endif
		VmaAllocator allocator{};VkBuffer buffer{};VmaAllocation allocation{};VkDeviceSize bytes=0;std::uint32_t count=0;
		std::shared_ptr<const Water::WaterPreparedBoundary> source;
		std::shared_ptr<const Water::WaterPreparedOutdoorBody> oceanSource;
		Scene::WorldPosition oceanReference{};OceanShapeMode oceanMode=OceanShapeMode::LegacyFinite;
		~VolumeBoundaryGpu(){if(buffer)vmaDestroyBuffer(allocator,buffer,allocation);}
	};
	struct WaterVolumePipeline
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterPassOwnerObservation activity{WaterPassOwnerKind::VolumePipeline};
#endif
		OceanShapeMode oceanFamily=OceanShapeMode::LegacyFinite;
		// Zero-count immutable descriptor data has no authored body dependency.
		// Keep it once per pipeline/allocator rather than churn it each frame.
		std::shared_ptr<VolumeBoundaryGpu> unboundedDummy;
		VkDevice device{};VkPhysicalDevice physical{};WaterRasterTarget target;
		std::vector<std::weak_ptr<VolumeBoundaryGpu>> boundaries; // Protected preparation owns this cache.
		VkRenderPass pass{};VkFramebuffer framebuffer{};VkDescriptorSetLayout descriptors{};VkPipelineLayout layout{};std::array<VkPipeline,2> pipelines{};
		~WaterVolumePipeline() {for(auto p:pipelines) if(p)vkDestroyPipeline(device,p,nullptr);if(layout)vkDestroyPipelineLayout(device,layout,nullptr);
			if(framebuffer)vkDestroyFramebuffer(device,framebuffer,nullptr);if(pass)vkDestroyRenderPass(device,pass,nullptr);if(descriptors)vkDestroyDescriptorSetLayout(device,descriptors,nullptr);}
	};
	std::shared_ptr<WaterVolumePipeline> PrepareWaterVolumePipeline(const WaterVolumePipelineRequest& in,std::string& reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		ObserveWaterPrepare(WaterPassPrepareKind::VolumePipeline);
#endif
		reason.clear();if(!in.volumeRequired)return {};VkShaderModule fullscreen{},multiply{},scatter{};
		try {
			Require(QualifiesOceanShapeShader(in.multiplyWords,in.oceanFamily)&&QualifiesOceanShapeShader(in.scatterWords,in.oceanFamily),"Underwater Ocean family marker differs from actual multiply/scatter SPIR-V.");
			Require(in.device&&in.physicalDevice&&in.meshShaderEnabled&&vkCmdDrawMeshTasksEXT&&in.target.owner&&in.target.viewId&&in.target.targetGeneration,"Underwater volume requires exact retained native target ownership.");
			const auto& t=in.target;const bool four=t.color.samples==VK_SAMPLE_COUNT_4_BIT;
			Require((t.color.samples==VK_SAMPLE_COUNT_1_BIT||four)&&t.identity.samples==t.color.samples&&t.depth.samples==t.color.samples
				&&SameExtent(t.color.extent,t.identity.extent)&&SameExtent(t.color.extent,t.depth.extent)&&Hdr(t.color.format)&&t.identity.format==VK_FORMAT_R32G32B32A32_UINT,"Underwater native attachment tuple is incompatible.");
			Require(t.color.image!=t.identity.image&&t.color.image!=t.depth.image&&t.identity.image!=t.depth.image,"Underwater native attachments alias.");
			VkFormatProperties blendSupport{};vkGetPhysicalDeviceFormatProperties(in.physicalDevice,t.color.format,&blendSupport);Require((blendSupport.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)!=0,"Underwater HDR format lacks native color blending.");
			QualifyImage(in.physicalDevice,t.color,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);QualifyImage(in.physicalDevice,t.identity,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
			QualifyImage(in.physicalDevice,t.depth,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT);
			VkPhysicalDeviceFeatures features{};vkGetPhysicalDeviceFeatures(in.physicalDevice,&features);
			Require(in.independentBlendEnabled&&features.independentBlend,"Underwater RGB blend with masked integer identity needs enabled independentBlend.");
			Require(!four||(in.sampleRateShadingEnabled&&features.sampleRateShading&&t.waterStaging),"Underwater4x requires actual per-sample shading and retained opaque color.");
			if(four) {QualifyImage(in.physicalDevice,t.resolvedColor,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
				Require(t.resolvedColor.image!=t.color.image&&t.resolvedColor.image!=t.identity.image&&t.resolvedColor.image!=t.depth.image&&t.resolvedColor.samples==VK_SAMPLE_COUNT_1_BIT&&SameExtent(t.color.extent,t.resolvedColor.extent)&&t.resolvedColor.format==t.color.format,"Underwater4x resolve source is not exact.");}
			auto result=std::make_shared<WaterVolumePipeline>();result->oceanFamily=in.oceanFamily;result->device=in.device;result->physical=in.physicalDevice;result->target=t;
			std::array<VkAttachmentDescription,4> attachments{};const auto count=four?4u:3u;
			for(std::uint32_t i=0;i<count;++i) {auto& a=attachments[i];a.format=i==0?t.color.format:(i==1?t.identity.format:(i==2?t.depth.format:t.resolvedColor.format));
				a.samples=i==3?VK_SAMPLE_COUNT_1_BIT:t.color.samples;a.loadOp=i==3?VK_ATTACHMENT_LOAD_OP_DONT_CARE:VK_ATTACHMENT_LOAD_OP_LOAD;a.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
				a.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;a.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
				a.initialLayout=i==3?VK_IMAGE_LAYOUT_UNDEFINED:(i==2?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
				a.finalLayout=i==2?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:((i==3||(!four&&i==0))?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);}
			const std::array<VkAttachmentReference,2> colors{{{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}}};
			const std::array<VkAttachmentReference,2> resolves{{{3,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{VK_ATTACHMENT_UNUSED,VK_IMAGE_LAYOUT_UNDEFINED}}};
			const VkAttachmentReference depth{2,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};VkSubpassDescription subpass{};subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
			subpass.colorAttachmentCount=2;subpass.pColorAttachments=colors.data();subpass.pDepthStencilAttachment=&depth;if(four)subpass.pResolveAttachments=resolves.data();
			constexpr VkPipelineStageFlags stages=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			// The shaders only read depth, but the attachment's STORE operation
			// is a depth write in late fragment tests and must be synchronized.
			constexpr VkAccessFlags access=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
			const std::array<VkSubpassDependency,2> deps{{{VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,stages,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,access,0},
				{0,VK_SUBPASS_EXTERNAL,stages,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,access,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,0}}};
			VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};pass.attachmentCount=count;pass.pAttachments=attachments.data();pass.subpassCount=1;pass.pSubpasses=&subpass;pass.dependencyCount=2;pass.pDependencies=deps.data();
			Require(vkCreateRenderPass(in.device,&pass,nullptr,&result->pass)==VK_SUCCESS,"Underwater read-only-depth LOAD pass creation failed.");
			const std::array views{t.color.view,t.identity.view,t.depth.view,t.resolvedColor.view};VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fb.renderPass=result->pass;fb.attachmentCount=count;fb.pAttachments=views.data();fb.width=t.color.extent.width;fb.height=t.color.extent.height;fb.layers=1;
			Require(vkCreateFramebuffer(in.device,&fb,nullptr,&result->framebuffer)==VK_SUCCESS,"Underwater exact native framebuffer creation failed.");
			const std::array<VkDescriptorSetLayoutBinding,3> bindings{{{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},{2,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}}};
			VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};di.bindingCount=3;di.pBindings=bindings.data();Require(vkCreateDescriptorSetLayout(in.device,&di,nullptr,&result->descriptors)==VK_SUCCESS,"Underwater private descriptor layout failed.");
			VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};li.setLayoutCount=1;li.pSetLayouts=&result->descriptors;Require(vkCreatePipelineLayout(in.device,&li,nullptr,&result->layout)==VK_SUCCESS,"Underwater pipeline layout failed.");
			fullscreen=Module(in.device,in.meshWords,5365u);multiply=Module(in.device,in.multiplyWords,4u);scatter=Module(in.device,in.scatterWords,4u);
			for(std::uint32_t index=0;index<2;++index) {
				std::array<VkPipelineShaderStageCreateInfo,2> shaders{};shaders[0]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};shaders[0].stage=VK_SHADER_STAGE_MESH_BIT_EXT;shaders[0].module=fullscreen;shaders[0].pName="main";shaders[1]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};shaders[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;shaders[1].module=index?scatter:multiply;shaders[1].pName="main";
				VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};vp.viewportCount=vp.scissorCount=1;
				VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};raster.polygonMode=VK_POLYGON_MODE_FILL;raster.cullMode=VK_CULL_MODE_NONE;raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;raster.lineWidth=1;
				VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};ms.rasterizationSamples=t.color.samples;ms.sampleShadingEnable=four;ms.minSampleShading=1;
				VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO}; // No depth test/write.
				std::array<VkPipelineColorBlendAttachmentState,2> blend{};blend[0].blendEnable=VK_TRUE;blend[0].colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT;
				blend[0].srcColorBlendFactor=index?VK_BLEND_FACTOR_ONE:VK_BLEND_FACTOR_ZERO;blend[0].dstColorBlendFactor=index?VK_BLEND_FACTOR_ONE:VK_BLEND_FACTOR_SRC_COLOR;blend[0].colorBlendOp=VK_BLEND_OP_ADD;blend[0].srcAlphaBlendFactor=VK_BLEND_FACTOR_ZERO;blend[0].dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE;blend[0].alphaBlendOp=VK_BLEND_OP_ADD;
				// Attachment1 is integer identity: blending disabled, every write masked.
				VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};cb.attachmentCount=2;cb.pAttachments=blend.data();
				const std::array dynamic{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dy.dynamicStateCount=2;dy.pDynamicStates=dynamic.data();
				VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};pi.stageCount=2;pi.pStages=shaders.data();pi.pViewportState=&vp;pi.pRasterizationState=&raster;pi.pMultisampleState=&ms;pi.pDepthStencilState=&ds;pi.pColorBlendState=&cb;pi.pDynamicState=&dy;pi.layout=result->layout;pi.renderPass=result->pass;
				Require(vkCreateGraphicsPipelines(in.device,VK_NULL_HANDLE,1,&pi,nullptr,&result->pipelines[index])==VK_SUCCESS,"Underwater native blend pipeline creation failed.");
			}
			vkDestroyShaderModule(in.device,fullscreen,nullptr);vkDestroyShaderModule(in.device,multiply,nullptr);vkDestroyShaderModule(in.device,scatter,nullptr);return result;
		} catch(const std::exception& e) {if(fullscreen)vkDestroyShaderModule(in.device,fullscreen,nullptr);if(multiply)vkDestroyShaderModule(in.device,multiply,nullptr);if(scatter)vkDestroyShaderModule(in.device,scatter,nullptr);reason=e.what();return {};}
	}
	struct WaterVolumeFrame
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		WaterPassOwnerObservation activity{WaterPassOwnerKind::VolumeFrame};
#endif
		VmaAllocator allocator{};std::shared_ptr<WaterVolumePipeline> pipeline;WaterVolumeFrameRequest source;
		struct Buffer {VkBuffer buffer{};VmaAllocation allocation{};VkDeviceSize bytes=0;};std::array<Buffer,1> buffers{};std::shared_ptr<VolumeBoundaryGpu> boundary;
		VkDescriptorPool pool{};VkDescriptorSet descriptor{};
		~WaterVolumeFrame() {if(pool)vkDestroyDescriptorPool(pipeline->device,pool,nullptr);for(auto& b:buffers)if(b.buffer)vmaDestroyBuffer(allocator,b.buffer,b.allocation);}
	};
	const WaterFrameToken& ReadWaterVolumeFrameToken(const WaterVolumeFrame& frame) noexcept {return frame.source.token;}
	std::shared_ptr<WaterVolumeFrame> PrepareWaterVolumeFrame(VmaAllocator allocator,std::shared_ptr<WaterVolumePipeline> pipeline,const WaterVolumeFrameRequest& in,std::string& reason)
	{
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
		ObserveWaterPrepare(WaterPassPrepareKind::VolumeFrame);
#endif
		reason.clear();if(!in.classifiedBody)return {};
		try {
			Require(allocator&&pipeline&&in.publication&&(in.classifiedBody->boundary||in.classifiedBody->outdoor),"Underwater frame has no immutable selected body/target.");const auto& token=in.token;const auto& t=pipeline->target;const auto& body=*in.classifiedBody;
			Require(token.frameId&&token.rendererGeneration==t.rendererGeneration&&token.backendGeneration==t.backendGeneration&&token.viewId==t.viewId&&token.targetGeneration==t.targetGeneration
				&&token.publicationRevision==in.publication->publicationRevision&&token.waterEpoch==in.publication->time.epoch&&token.waterTick==in.publication->time.tick
				&&body.enabled&&body.identity.sceneGeneration==in.publication->sceneGeneration&&std::find(in.publication->bodies.begin(),in.publication->bodies.end(),in.classifiedBody)!=in.publication->bodies.end(),"Underwater classification/target token is stale.");
			Require(ValidateWaterOpticsControls(in.optics,reason),"Underwater optics values are invalid.");
			const auto camera=Scene::LocalizeWorldPosition(in.cameraPosition,in.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			const auto top=Scene::LocalizeWorldPosition(in.surfacePositionAtCamera,in.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			std::shared_ptr<const OceanNativeShape> ocean;
			if(body.outdoor&&body.outdoor->preset==Water::WaterPreset::Ocean){const auto prepared=PrepareOceanNativeShape(in.publication,in.classifiedBody,in.currentReference);Require(prepared.Succeeded(),(std::string("Ocean volume shape rejected, reason ")+OceanShapeReasonText(prepared.reason)).c_str());ocean=prepared.shape;
				Require(QualifyStillOceanVolume(*ocean,in.oceanWaves.get())==OceanShapeReason::None,"Ocean volume needs exact retained built-in still wave/time provenance; moving tops are unsupported.");
				Require(pipeline->oceanFamily==OceanShapeMode::RectangleUnion||(pipeline->oceanFamily==OceanShapeMode::Unbounded&&ocean->mode==OceanShapeMode::Unbounded),"Ocean volume needs its actual qualified shader shape family.");
				Require(in.surfacePositionAtCamera.cell.y==ocean->seaPosition.cell.y&&in.surfacePositionAtCamera.offsetMetres.y==ocean->seaPosition.offsetMetres.y&&in.surfaceNormalAtCamera==glm::vec3(0,1,0),"Ocean still volume was given a moving/nonplanar top.");}
			Require(ocean||body.boundary,"Finite underwater frame has no boundary.");
			const auto origin=Scene::LocalizeWorldPosition(ocean?ocean->seaPosition:body.boundary->waterlineOrigin,in.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			Require(camera.Succeeded()&&top.Succeeded()&&origin.Succeeded()&&VolumeFinite(in.surfaceNormalAtCamera)&&in.surfaceNormalAtCamera.y>0.001f,"Underwater sampled current surface cannot localize.");
			bool wet=false;if(ocean)wet=OceanRectangleWet(*ocean,{camera.offsetMetres.x,camera.offsetMetres.z});else{const auto footprint=Water::ClassifyWaterFootprint(*body.boundary,in.cameraPosition);Require(footprint.Succeeded(),"Underwater footprint is invalid.");wet=footprint.wet;}
			const double bottom=ocean?ocean->bottomLocalMetres:origin.offsetMetres.y-body.boundary->bottomDepthMetres;
			if(!wet||camera.offsetMetres.y>top.offsetMetres.y||camera.offsetMetres.y<bottom)return {};
			Require(std::isfinite(in.waterlineTransitionMetres)&&in.waterlineTransitionMetres>0&&in.waterlineTransitionMetres<=2,"Underwater waterline transition is invalid.");
			const auto normal=glm::normalize(in.surfaceNormalAtCamera);VolumeViewGpu view{};view.inverse=in.inverseRasterViewProjection;
			for(auto value:view.inverse)Require(std::isfinite(value),"Underwater inverse raster matrix is nonfinite.");
			view.cameraImmersion={float(camera.offsetMetres.x),float(camera.offsetMetres.y),float(camera.offsetMetres.z),std::clamp(float(top.offsetMetres.y-camera.offsetMetres.y)/in.waterlineTransitionMetres,0.0f,1.0f)};
			view.topPlane={normal.x,normal.y,normal.z,-glm::dot(normal,glm::vec3(top.offsetMetres))};
			view.absorptionVisibility={in.optics.absorptionPerMetre.x,in.optics.absorptionPerMetre.y,in.optics.absorptionPerMetre.z,in.optics.visibilityMetres};
			view.scatterBottom={in.optics.underwaterColorLinear.x,in.optics.underwaterColorLinear.y,in.optics.underwaterColorLinear.z,float(bottom)};view.limits={in.optics.visibilityMetres*8,ocean?float(ocean->mode):0,0,0};
			view.footprintOrigin={float(origin.offsetMetres.x),float(origin.offsetMetres.z),0,0};
			std::shared_ptr<VolumeBoundaryGpu> boundary;
			// Ocean rectangle values depend on reference XZ only. Camera height
			// changes the small view packet, not this immutable cached shape.
			std::erase_if(pipeline->boundaries,[](const auto& entry){return entry.expired();});
			if(!boundary)for(const auto& entry:pipeline->boundaries)if(auto candidate=entry.lock();candidate&&candidate->allocator==allocator&&(ocean?(candidate->oceanSource==body.outdoor&&candidate->oceanMode==ocean->mode&&(ocean->rectangles.empty()||(candidate->oceanReference.cell.x==in.currentReference.cell.x&&candidate->oceanReference.cell.z==in.currentReference.cell.z&&candidate->oceanReference.offsetMetres.x==in.currentReference.offsetMetres.x&&candidate->oceanReference.offsetMetres.z==in.currentReference.offsetMetres.z))):(!candidate->oceanSource&&candidate->source==body.boundary))){boundary=std::move(candidate);break;}
			if(!boundary){std::vector<WaterDraft::Float4> edges;
				const auto addRing=[&](const Water::WaterRing& ring,bool hole){Require(ring.vertices.size()>=3,"Underwater ring is incomplete.");double area=0;
					for(std::size_t i=0;i<ring.vertices.size();++i){const auto a=ring.vertices[i],b=ring.vertices[(i+1)%ring.vertices.size()];area+=a.x*b.y-a.y*b.x;}
					Require(std::isfinite(area)&&area!=0,"Underwater ring orientation is invalid.");const bool reverse=(area<0)!=hole;
					for(std::size_t i=0;i<ring.vertices.size();++i){auto a=ring.vertices[i],b=ring.vertices[(i+1)%ring.vertices.size()];if(reverse)std::swap(a,b);edges.push_back({float(a.x),float(a.y),float(b.x),float(b.y)});}};
				if(ocean){edges=ocean->rectangles;if(edges.empty())edges.push_back({});}else{addRing(body.boundary->outer,false);for(const auto& hole:body.boundary->cutouts)addRing(hole,true);Require(edges.size()<=Water::kMaximumWaterBoundaryVertices,"Underwater footprint exceeds checked body limits.");}
				boundary=std::make_shared<VolumeBoundaryGpu>();boundary->allocator=allocator;boundary->source=body.boundary;boundary->oceanSource=ocean?body.outdoor:nullptr;boundary->oceanReference=in.currentReference;boundary->oceanMode=ocean?ocean->mode:OceanShapeMode::LegacyFinite;boundary->count=ocean?std::uint32_t(ocean->rectangles.size()):std::uint32_t(edges.size());boundary->bytes=edges.size()*sizeof(edges[0]);
				VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=boundary->bytes;bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;VmaAllocationCreateInfo ai{};ai.usage=VMA_MEMORY_USAGE_AUTO;ai.requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;ai.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT;VmaAllocationInfo mapped{};
				Require(vmaCreateBuffer(allocator,&bi,&ai,&boundary->buffer,&boundary->allocation,&mapped)==VK_SUCCESS&&mapped.pMappedData,"Underwater immutable footprint allocation failed.");std::memcpy(mapped.pMappedData,edges.data(),boundary->bytes);Require(vmaFlushAllocation(allocator,boundary->allocation,0,boundary->bytes)==VK_SUCCESS,"Underwater immutable footprint flush failed.");
				if(ocean&&ocean->rectangles.empty()){boundary->source.reset();boundary->oceanSource.reset();pipeline->unboundedDummy=boundary;}else pipeline->boundaries.push_back(boundary);
			}
			view.shape={t.color.extent.width,t.color.extent.height,std::uint32_t(t.color.samples),boundary->count};
			auto out=std::make_shared<WaterVolumeFrame>();out->allocator=allocator;out->pipeline=std::move(pipeline);out->source=in;out->boundary=std::move(boundary);
			const auto upload=[&](std::size_t index,const void* data,std::size_t bytes){auto& b=out->buffers[index];b.bytes=bytes;VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=bytes;bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
				VmaAllocationCreateInfo ai{};ai.usage=VMA_MEMORY_USAGE_AUTO;ai.requiredFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;ai.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT|VMA_ALLOCATION_CREATE_MAPPED_BIT;VmaAllocationInfo mapped{};
				Require(vmaCreateBuffer(allocator,&bi,&ai,&b.buffer,&b.allocation,&mapped)==VK_SUCCESS&&mapped.pMappedData,"Underwater immutable upload failed.");std::memcpy(mapped.pMappedData,data,bytes);Require(vmaFlushAllocation(allocator,b.allocation,0,bytes)==VK_SUCCESS,"Underwater upload flush failed.");};
			upload(0,&view,sizeof(view));
			const std::array<VkDescriptorPoolSize,2> sizes{{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1}}};VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pool.maxSets=1;pool.poolSizeCount=2;pool.pPoolSizes=sizes.data();Require(vkCreateDescriptorPool(out->pipeline->device,&pool,nullptr,&out->pool)==VK_SUCCESS,"Underwater descriptor pool failed.");
			VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};allocation.descriptorPool=out->pool;allocation.descriptorSetCount=1;allocation.pSetLayouts=&out->pipeline->descriptors;Require(vkAllocateDescriptorSets(out->pipeline->device,&allocation,&out->descriptor)==VK_SUCCESS,"Underwater immutable descriptor failed.");
			const std::array<VkDescriptorBufferInfo,2> infos{{{out->buffers[0].buffer,0,out->buffers[0].bytes},{out->boundary->buffer,0,out->boundary->bytes}}};std::array<VkWriteDescriptorSet,3> writes{};
			for(std::uint32_t i=0;i<2;++i){auto& w=writes[i];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=out->descriptor;w.dstBinding=i;w.descriptorCount=1;w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;w.pBufferInfo=&infos[i];}
			const VkDescriptorImageInfo depth{VK_NULL_HANDLE,t.depth.view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};auto& w=writes[2];w={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=out->descriptor;w.dstBinding=2;w.descriptorCount=1;w.descriptorType=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;w.pImageInfo=&depth;vkUpdateDescriptorSets(out->pipeline->device,3,writes.data(),0,nullptr);return out;
		} catch(const std::exception& e){reason=e.what();return {};}
	}
	bool RecordWaterVolumePass(VkCommandBuffer cmd,std::shared_ptr<const WaterVolumeFrame> frame,const WaterFrameToken& token,
		WaterImageState color,WaterImageState identity,WaterImageState depth,bool surfaceFollows,WaterVolumeRecordedUse& use) noexcept
	{
		use={};if(!cmd||!frame||!frame->pipeline||frame->source.token!=token||!color.stages||!identity.stages||!depth.stages||!frame->descriptor)return false;
		const auto& p=*frame->pipeline;const auto& t=p.target;const bool four=t.color.samples==VK_SAMPLE_COUNT_4_BIT;
		const WaterImageState colorLoad{VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
		const WaterImageState readDepth{VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT};
		VolumeBarrier(cmd,t.color.image,VK_IMAGE_ASPECT_COLOR_BIT,color,colorLoad);VolumeBarrier(cmd,t.identity.image,VK_IMAGE_ASPECT_COLOR_BIT,identity,colorLoad);VolumeBarrier(cmd,t.depth.image,VK_IMAGE_ASPECT_DEPTH_BIT,depth,readDepth);
		VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};begin.renderPass=p.pass;begin.framebuffer=p.framebuffer;begin.renderArea.extent=t.color.extent;vkCmdBeginRenderPass(cmd,&begin,VK_SUBPASS_CONTENTS_INLINE);
		const VkViewport viewport{0,0,float(t.color.extent.width),float(t.color.extent.height),0,1};const VkRect2D scissor{{0,0},t.color.extent};vkCmdSetViewport(cmd,0,1,&viewport);vkCmdSetScissor(cmd,0,1,&scissor);
		vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,p.layout,0,1,&frame->descriptor,0,nullptr);for(auto pipeline:p.pipelines){vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
			waterMeshCommands.fetch_add(1,std::memory_order_relaxed);
#endif
			vkCmdDrawMeshTasksEXT(cmd,1,1,1);}vkCmdEndRenderPass(cmd);
		auto finalColor=four?colorLoad:WaterImageState{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT};
		// The layout stays read-only through the volume pass. Its depth STORE
		// still writes, so a following transition must wait for that write.
		auto storedDepth=readDepth;
		storedDepth.access|=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		auto finalDepth=storedDepth;
		auto finalIdentity = colorLoad;
		if(surfaceFollows && !four){VolumeBarrier(cmd,t.color.image,VK_IMAGE_ASPECT_COLOR_BIT,finalColor,colorLoad);finalColor=colorLoad;}
		if(surfaceFollows||!four){finalDepth={VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};VolumeBarrier(cmd,t.depth.image,VK_IMAGE_ASPECT_DEPTH_BIT,storedDepth,finalDepth);}
		if (four && !surfaceFollows)
		{
			// A volume-only camera skips the surface render pass that normally
			// transitions native identity for the ordered sample-zero resolve.
			finalIdentity = {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT};
			VolumeBarrier(cmd, t.identity.image, VK_IMAGE_ASPECT_COLOR_BIT, colorLoad, finalIdentity);
		}
		use.owner=std::move(frame);use.command=cmd;use.token=token;use.color=finalColor;use.identity=finalIdentity;use.depth=finalDepth;use.fullscreenDraws=2;use.resolvedColor=four?WaterImageState{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT}:finalColor;return true;
	}
}
