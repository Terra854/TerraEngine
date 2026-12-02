#include "VulkanWaterContactFrame.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		struct Abi
		{
			std::unordered_map<std::uint32_t,std::uint32_t> sets,bindings,pointers,variables,storage,structures,arrays,strides,locations,vectorTypes,floatWidths,uintWidths,specIds,specValues,specTypes,offsets;
			bool entry=false,functions=false,open=false,vertices=false,primitives=false,localSize=false;
		};
		bool Parse(std::span<const std::uint32_t> words,std::uint32_t model,Abi& a)
		{
			if(words.size()<5||words[0]!=0x07230203u)return false;
			for(std::size_t i=5;i<words.size();){const auto count=words[i]>>16,op=words[i]&65535u;if(!count||count>words.size()-i)return false;const auto* w=words.data()+i;
				if(op==15u){if(a.entry||count<5||w[1]!=model||w[3]!=0x6e69616du||w[4]!=0)return false;a.entry=true;}
				if(op==54u){if(a.open)return false;a.open=true;a.functions=true;}if(op==56u){if(!a.open||count!=1)return false;a.open=false;}
				if(op==16u&&count>=3&&w[2]==12u)return false;
				if(op==16u&&count>=4){if(w[2]==26u&&w[3]==34u)a.vertices=true;if(w[2]==5270u&&w[3]==64u)a.primitives=true;if(w[2]==17u&&count==6&&w[3]==32u&&w[4]==1u&&w[5]==1u)a.localSize=true;}
				if(op==71u&&count==4){if(w[2]==34u)a.sets[w[1]]=w[3];if(w[2]==33u)a.bindings[w[1]]=w[3];if(w[2]==6u)a.strides[w[1]]=w[3];if(w[2]==30u)a.locations[w[1]]=w[3];if(w[2]==1u)a.specIds[w[1]]=w[3];if(w[2]==11u&&(w[3]==20u||w[3]==22u))return false;}
				if(op==72u&&count==5&&w[2]==0u&&w[3]==35u)a.offsets[w[1]]=w[4];if(op==32u&&count==4){a.pointers[w[1]]=w[3];a.storage[w[1]]=w[2];}
				if(op==59u&&count>=4){a.variables[w[2]]=w[1];a.storage[w[2]]=w[3];}
				if(op==30u&&count==3)a.structures[w[1]]=w[2];if(op==29u&&count==3)a.arrays[w[1]]=w[2];
				if(op==23u&&count==4&&w[3]==4)a.vectorTypes[w[1]]=w[2];if(op==22u&&count==3)a.floatWidths[w[1]]=w[2];if(op==21u&&count==4&&w[3]==0)a.uintWidths[w[1]]=w[2];
				if(op==50u&&count==4){a.specTypes[w[2]]=w[1];a.specValues[w[2]]=w[3];}
				if(op==99u||(op>=227u&&op<=242u))return false;i+=count;
			}
			return a.entry&&a.functions&&!a.open;
		}
		bool Buffers(const Abi& a)
		{
			unsigned mask=0;for(const auto& [id,set]:a.sets){if(set!=0||!a.bindings.contains(id)||a.bindings.at(id)>1)return false;const auto binding=a.bindings.at(id);if(mask&(1u<<binding))return false;mask|=1u<<binding;
				if(!a.variables.contains(id))return false;const auto p=a.variables.at(id);if(!a.pointers.contains(p)||!a.storage.contains(p)||a.storage.at(p)!=12u)return false;const auto structure=a.pointers.at(p);if(!a.structures.contains(structure)||!a.offsets.contains(structure)||a.offsets.at(structure)!=0)return false;const auto array=a.structures.at(structure);if(!a.arrays.contains(array)||!a.strides.contains(array)||a.strides.at(array)!=(binding==0?160u:96u))return false;}
			return mask==3;
		}
	}
	bool QualifiesWaterContactEffectShaders(std::span<const std::uint32_t> mesh,std::span<const std::uint32_t> fragment,std::string& reason) noexcept
	{
		try{Abi m,f;if(!Parse(mesh,5365u,m)||!m.vertices||!m.primitives||!m.localSize||!Buffers(m)){reason="Contact mesh must expose exact capsule34/64 and160/96 buffer ABI.";return false;}
			if(!Parse(fragment,4u,f)||!Buffers(f)){reason="Contact fragment must expose the exact read-only effect buffer ABI.";return false;}bool marker=false;for(const auto& [id,spec]:f.specIds)if(spec==701u&&f.specValues.contains(id)&&f.specValues.at(id)==0x434f4e54u&&f.specTypes.contains(id)&&f.uintWidths.contains(f.specTypes.at(id))&&f.uintWidths.at(f.specTypes.at(id))==32)marker=true;
			unsigned outputs=0;for(const auto& [id,type]:f.variables)if(f.storage.at(id)==3u){if(!f.locations.contains(id)||f.locations.at(id)!=0||!f.pointers.contains(type)){reason="Contact fragment may write HDR color0 only.";return false;}const auto vector=f.pointers.at(type);if(!f.vectorTypes.contains(vector)||!f.floatWidths.contains(f.vectorTypes.at(vector))||f.floatWidths.at(f.vectorTypes.at(vector))!=32){reason="Contact HDR output must be float4/32-bit.";return false;}++outputs;}
			if(!marker||outputs!=1){reason="Contact fragment family marker or sole HDR output is absent.";return false;}reason.clear();return true;
		}catch(...){try{reason="Contact shader ABI inspection failed.";}catch(...){}return false;}
	}
	bool ValidateWaterContactEffectUpload(const WaterContactEffectUpload& packet,std::string& reason) noexcept
	{
		try{const auto fail=[&](const char* text){reason=text;return false;};if(!packet.observations||!packet.observations->water||packet.historyReuseAllowed||packet.segments.empty()||packet.segments.size()>2048||packet.rows.size()!=packet.segments.size())return fail("Contact upload lacks exact current-only typed rows.");const auto& water=*packet.observations->water;
			if(!water.sceneGeneration||!water.publicationRevision||!water.time.epoch||!std::isfinite(water.time.seconds)||water.time.seconds<0||packet.observations->events.size()>2048)return fail("Contact retained Water/event scope is invalid.");
			if(!packet.token.frameId||!packet.token.rendererGeneration||!packet.token.backendGeneration||!packet.token.viewId||!packet.token.targetGeneration||packet.token.publicationRevision!=water.publicationRevision||packet.token.waterEpoch!=water.time.epoch||packet.token.waterTick!=water.time.tick||!packet.view.extentAndCount[0]||!packet.view.extentAndCount[1]||packet.view.extentAndCount[2]!=packet.rows.size()||packet.view.extentAndCount[3]||packet.view.recordingTokens!=WaterDraft::UInt4{std::uint32_t(packet.token.frameId),std::uint32_t(packet.token.frameId>>32),0,0})return fail("Contact upload token/extent differs from its retained Water/view.");
			const auto reference=Scene::NormalizeWorldPosition(packet.reference);if(!reference.Succeeded()||reference.position!=packet.reference)return fail("Contact reference is not canonical.");for(float x:packet.view.currentRasterViewProjection)if(!std::isfinite(x))return fail("Contact projection is nonfinite.");for(const auto* value:{&packet.view.cameraLocal,&packet.view.directionToLightIntensity,&packet.view.lightRadiance,&packet.view.ambientRadiance})for(float x:*value)if(!std::isfinite(x))return fail("Contact copied lighting/camera is nonfinite.");if(packet.view.cameraLocal[3]!=1)return fail("Contact camera position lacks its exact point marker.");
			std::size_t eventCursor=0;
			for(std::size_t i=0;i<packet.rows.size();++i){const auto& row=packet.rows[i];const auto& gpu=packet.segments[i];if(!row||!row->actorOwner||!row->actorOwner->contacts||!row->contactOwner||!row->completionOwner||!row->body||std::find(water.bodies.begin(),water.bodies.end(),row->body)==water.bodies.end())return fail("Contact native row has no retained observed/contact/completion/body owner.");
				if(!row->contactOwner->water||row->key.source!=row->mark.source||row->key.body!=row->mark.body||row->key.epoch!=row->mark.time.epoch||row->key.providerTick!=row->mark.providerTick||row->key.sequence!=row->mark.sequence||!row->mark.sequence
					||row->body->identity!=row->mark.body||row->body->componentGeneration!=row->mark.componentGeneration||row->body->transformRevision!=row->mark.transformRevision
					||row->actorOwner->contacts->guard.sceneGeneration!=water.sceneGeneration||row->actorOwner->contacts->guard.waterEpoch!=water.time.epoch
					||row->completionOwner->token.frame!=row->key.frame||row->completionOwner->token.request.world!=row->key.world||row->completionOwner->token.request.tick!=row->key.providerTick
					||row->completionOwner->token.waterTime.epoch!=row->mark.time.epoch||row->completionOwner->token.waterTime.tick!=row->mark.time.tick||row->completionOwner->token.waterTime.seconds!=row->mark.time.seconds
					||std::find(row->actorOwner->contacts->completed.begin(),row->actorOwner->contacts->completed.end(),row->completionOwner)==row->actorOwner->contacts->completed.end())return fail("Contact retained event/step/body identity changed.");
				// Prepared rows preserve event order; one linear pass validates
				// membership/uniqueness without quadratic scans or allocations.
				while(eventCursor<packet.observations->events.size()&&packet.observations->events[eventCursor]!=row)++eventCursor;
				if(eventCursor==packet.observations->events.size())return fail("Contact rows are not an ordered retained event subset.");++eventCursor;
				if(gpu.previousTail!=WaterDraft::Float4{}||gpu.previousHead!=WaterDraft::Float4{}||gpu.sourceFlags!=WaterDraft::UInt4{std::uint32_t(i),std::uint32_t(row->mark.sequence),std::uint32_t(row->mark.sequence>>32),0}||gpu.headKind[3]!=float(row->kind))return fail("Contact native row forged history or changed typed event identity.");
				for(const auto* values:{&gpu.tailRadius,&gpu.headKind,&gpu.colorOpacity})for(float x:*values)if(!std::isfinite(x))return fail("Contact GPU row is nonfinite.");if(gpu.tailRadius[3]<1e-5||gpu.tailRadius[3]>.25f||gpu.colorOpacity[3]<0||gpu.colorOpacity[3]>1||std::any_of(gpu.colorOpacity.begin(),gpu.colorOpacity.begin()+3,[](float x){return x<0;}))return fail("Contact native geometry/opacity exceeds its bounded contract.");}
			reason.clear();return true;
		}catch(...){try{reason="Contact packet validation failed.";}catch(...){}return false;}
	}
}
