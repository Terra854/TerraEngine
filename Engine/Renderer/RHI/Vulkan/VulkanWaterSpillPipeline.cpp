#include "VulkanWaterSpillPipeline.h"
#include "WaterSpillValidation.h"
#include "Water/WaterWaveEffectsPublication.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
namespace TerraEngine::Renderer::Vulkan
{
	bool QualifiesWaterSpillMeshShader(std::span<const std::uint32_t> words,bool enabled) noexcept
	{
		// Follow the actual b4 variable's type chain. A stray16-byte stride on
		// some other buffer cannot certify this optional normal binding.
		try{if(words.size()<5||words[0]!=0x07230203u)return false;
			std::unordered_map<std::uint32_t,std::uint32_t> sets,bindings,pointers,variables,arrays,strides,vectors,floatWidths,structs,offsets,storage;bool functionOpen=false,functionSeen=false,entry=false;
			for(std::size_t i=5;i<words.size();){const auto n=words[i]>>16,op=words[i]&65535u;if(!n||n>words.size()-i)return false;const auto* w=words.data()+i;
				if(op==54u){if(functionOpen)return false;functionOpen=true;functionSeen=true;}if(op==56u){if(!functionOpen||n!=1u)return false;functionOpen=false;}
				if(op==15u){if(entry||n<5u||w[1]!=5365u||w[3]!=0x6e69616du||w[4]!=0u)return false;entry=true;}
				if(op==71u&&n==4u){if(w[2]==34u)sets[w[1]]=w[3];if(w[2]==33u)bindings[w[1]]=w[3];if(w[2]==6u)strides[w[1]]=w[3];}
				if(op==72u&&n==5u&&w[2]==0&&w[3]==35u)offsets[w[1]]=w[4];
				if(op==32u&&n==4u){pointers[w[1]]=w[3];storage[w[1]]=w[2];}
				if(op==59u&&n>=4u)variables[w[2]]=w[1];
				if(op==29u&&n==3u)arrays[w[1]]=w[2];if(op==30u&&n==3u)structs[w[1]]=w[2];
				if(op==23u&&n==4u&&w[3]==4u)vectors[w[1]]=w[2];if(op==22u&&n==3u)floatWidths[w[1]]=w[2];i+=n;}
			if(!entry||!functionSeen||functionOpen)return false;std::uint32_t normal=0;for(const auto& [id,set]:sets)if(set==0){if(!bindings.contains(id)||bindings.at(id)>4u)return false;if(bindings.at(id)==4u){if(normal)return false;normal=id;}}
			if(!enabled)return normal==0;if(!normal||!variables.contains(normal))return false;const auto pointer=variables.at(normal);
			if(!pointers.contains(pointer)||!storage.contains(pointer)||(storage.at(pointer)!=12u&&storage.at(pointer)!=2u))return false;const auto structure=pointers.at(pointer);
			if(!structs.contains(structure)||!offsets.contains(structure)||offsets.at(structure)!=0)return false;const auto array=structs.at(structure);
			if(!arrays.contains(array)||!strides.contains(array)||strides.at(array)!=16)return false;const auto vector=arrays.at(array);
			return vectors.contains(vector)&&floatWidths.contains(vectors.at(vector))&&floatWidths.at(vectors.at(vector))==32;
		}catch(...){return false;}
	}
	bool QualifiesWaterSpillOpticalFragment(std::span<const std::uint32_t> words) noexcept
	{
		try{if(words.size()<5||words[0]!=0x07230203u)return false;std::vector<std::uint32_t> locations,inputs;
			for(std::size_t i=5;i<words.size();){const auto count=words[i]>>16,op=words[i]&65535u;if(!count||count>words.size()-i)return false;
				if(op==71u&&count==4u&&words[i+2]==30u&&words[i+3]==9u)locations.push_back(words[i+1]);if(op==59u&&count>=4u&&words[i+3]==1u)inputs.push_back(words[i+2]);i+=count;}
			return std::any_of(locations.begin(),locations.end(),[&](auto id){return std::find(inputs.begin(),inputs.end(),id)!=inputs.end();});
		}catch(...){return false;}
	}
	std::shared_ptr<const WaterSurfaceUpload> AppendWaterSpillUpload(std::shared_ptr<const WaterSurfaceUpload> base,
		const WaterUploadRequest& input,const WaterSpillViewKey& key,std::string& reason)
	{
		try{
			if(!base||base->token!=input.token||base->publication.current!=input.publication.current||base->currentReference!=input.currentReference||base->triangles.size()>input.maximumTriangles||base->spillBase||!base->spillNormals.empty()||key.token!=base->token||key.previousAcceptedNativeFrameId!=input.previousAcceptedNativeFrameId
				||key.width!=base->view.extents[0]||key.height!=base->view.extents[1]||base->preparedBodyRows.size()!=base->bodies.size()||base->renderedRows.size()!=base->bodies.size())throw std::runtime_error("Spill append has mismatched immutable base/view rows.");
			const auto effects=base->publication.effects;if(!effects||effects->currentWater!=base->publication.current){reason.clear();return base;}
			std::shared_ptr<WaterSurfaceUpload> output;
			for(std::size_t rowIndex=0;rowIndex<base->bodies.size();++rowIndex){const auto body=base->preparedBodyRows[rowIndex];
				const auto effect=std::find_if(effects->bodies.begin(),effects->bodies.end(),[&](const auto& r){return r.body==body;});
				if(effect==effects->bodies.end()||!effect->spillsEnabled||effect->gate!=Water::WaveEffectsBodyGate::Prepared||!effect->crests||effect->crests->spills.empty())continue;
				if(effect->crests->publication!=base->publication.current||effect->crests->body!=body)throw std::runtime_error("Spill packet does not belong to current Water body.");
			std::uint64_t previousId=0;
			for(const auto& actor:effect->crests->spills){const double cap=std::min({1.0,.05*actor.wavelengthMetres,.5*actor.physicalHeightMetres,.195*actor.depthMetres});
				if(!std::isfinite(actor.wavelengthMetres)||actor.wavelengthMetres<=0||!std::isfinite(actor.physicalHeightMetres)||actor.physicalHeightMetres<=0||!std::isfinite(actor.depthMetres)||actor.depthMetres<=0||!actor.probeId||actor.probeId<=previousId||!std::isfinite(cap)||cap<=0||!std::isfinite(actor.radiusMetres)||actor.radiusMetres<=0||actor.radiusMetres>cap
					||!std::isfinite(actor.halfWidthMetres)||actor.halfWidthMetres<=0||actor.halfWidthMetres>std::min(.1*actor.wavelengthMetres,2*actor.radiusMetres)
					||!std::isfinite(actor.strength)||actor.strength<=0||actor.strength>1||!std::isfinite(actor.travelDirection.x)||!std::isfinite(actor.travelDirection.y)
					||std::abs(glm::dot(actor.travelDirection,actor.travelDirection)-1)>1e-10)throw std::runtime_error("Spill actor exceeds bounded original crest envelope.");previousId=actor.probeId;}
				WaterSpillAcceptedPrevious prior;
				if(input.previousRenderedWater&&input.previousAcceptedNativeFrameId&&(base->view.state[0]&1u))for(const auto& r:input.previousRenderedRows)if(r.body==body&&r.spillGeometry){prior={r.spillGeometry,input.previousAcceptedNativeFrameId};break;}
				const auto prepared=PrepareWaterSpillGeometry(effect->crests,key,prior);if(!prepared.geometry)throw std::runtime_error("Spill geometry cannot qualify its exact retained source.");
				auto mesh=std::make_shared<WaterSpillGeometry>(*prepared.geometry);const auto& gpu=base->bodies[rowIndex];
				const auto origin=Scene::ApplyWorldDelta(input.currentReference,{{},{gpu.currentOriginLocal[0],gpu.currentOriginLocal[1],gpu.currentOriginLocal[2]}});if(!origin.Succeeded())throw std::runtime_error("Spill base origin overflow.");
				Scene::WorldPosition oldOrigin{};if(mesh->previousQualified){const auto old=Scene::ApplyWorldDelta(input.previousReference,{{},{gpu.previousOriginLocal[0],gpu.previousOriginLocal[1],gpu.previousOriginLocal[2]}});if(!old.Succeeded()||gpu.previousOriginLocal[3]!=1)mesh->previousQualified=false;else oldOrigin=old.position;}
				const SpillValidation::TriangleGate gate(*body,mesh->source->time,input.currentReference);
				std::vector<SpillValidation::Vertex> actual(mesh->vertices.size());for(std::size_t i=0;i<mesh->vertices.size();++i){auto& vertex=mesh->vertices[i];if(vertex.currentPosition[3]!=1)continue;
					const auto world=Scene::ApplyWorldDelta(mesh->origin,{{},{vertex.currentPosition[0],vertex.currentPosition[1],vertex.currentPosition[2]}});if(!world.Succeeded())throw std::runtime_error("Spill vertex overflow.");const auto local=Scene::LocalizeWorldPosition(world.position,origin.position,8192);if(!local.Succeeded())throw std::runtime_error("Spill vertex outside exact base range.");vertex.currentPosition={float(local.offsetMetres.x),float(local.offsetMetres.y),float(local.offsetMetres.z),1};
					// Reconstruct the actual shader float addition, not an ideal double position.
					const glm::vec3 draw{vertex.currentPosition[0]+gpu.currentOriginLocal[0],vertex.currentPosition[1]+gpu.currentOriginLocal[1],vertex.currentPosition[2]+gpu.currentOriginLocal[2]};const auto emitted=Scene::ApplyWorldDelta(input.currentReference,{{},glm::dvec3(draw)});if(!emitted.Succeeded())throw std::runtime_error("Spill draw position overflow.");actual[i]=gate.Qualify(emitted.position);
					if(mesh->previousQualified&&vertex.previousPosition[3]==1){const auto old=Scene::ApplyWorldDelta(mesh->previousOrigin,{{},{vertex.previousPosition[0],vertex.previousPosition[1],vertex.previousPosition[2]}});const auto localized=old.Succeeded()?Scene::LocalizeWorldPosition(old.position,oldOrigin,8192):Scene::WorldLocalizationResult{};if(!localized.Succeeded())mesh->previousQualified=false;else vertex.previousPosition={float(localized.offsetMetres.x),float(localized.offsetMetres.y),float(localized.offsetMetres.z),1};}}
				mesh->triangles.erase(std::remove_if(mesh->triangles.begin(),mesh->triangles.end(),[&](const auto& t){return !gate.Accept({actual[t.indicesAndBody[0]],actual[t.indicesAndBody[1]],actual[t.indicesAndBody[2]]});}),mesh->triangles.end());
				if(mesh->previousQualified&&(!prior.geometry||prior.geometry->triangles.size()!=mesh->triangles.size()||!std::equal(mesh->triangles.begin(),mesh->triangles.end(),prior.geometry->triangles.begin(),[](const auto&a,const auto&b){return a.indicesAndBody==b.indicesAndBody;})))mesh->previousQualified=false;
				if(!mesh->previousQualified)for(auto& vertex:mesh->vertices)vertex.previousPosition={};mesh->origin=origin.position;mesh->previousOrigin=oldOrigin;
				if(mesh->triangles.empty())continue;
				const auto& priorOutput=output?*output:*base;
				if(mesh->triangles.size()>input.maximumTriangles-priorOutput.triangles.size()||mesh->vertices.size()>std::numeric_limits<std::uint32_t>::max()-priorOutput.vertices.size())throw std::runtime_error("Spill append exceeds native Water triangle budget.");
				// Clone only after a real survivor. Reserve space for the base
				// and this spill before copying so appending does not allocate
				// again and move the whole base mesh.
				if (!output)
				{
					output = std::make_shared<WaterSurfaceUpload>();
					output->vertices.reserve(base->vertices.size() + mesh->vertices.size());
					output->triangles.reserve(base->triangles.size() + mesh->triangles.size());
					*output = *base;
					output->spillNormals.reserve(base->vertices.size() + mesh->normals.size());
					output->spillNormals.resize(output->vertices.size());
					output->spillBase = base;
				}
				const auto vertexBase=std::uint32_t(output->vertices.size());output->vertices.insert(output->vertices.end(),mesh->vertices.begin(),mesh->vertices.end());for(const auto& n:mesh->normals)output->spillNormals.push_back(n.normalAndValid);
				for(auto triangle:mesh->triangles){for(unsigned corner=0;corner<3;++corner)triangle.indicesAndBody[corner]+=vertexBase;triangle.indicesAndBody[3]=std::uint32_t(rowIndex);output->triangles.push_back(triangle);}output->renderedRows[rowIndex].spillGeometry=mesh;
			}
			reason.clear();return output?output:base;
		}catch(const std::exception& e){reason=e.what();return {};}
	}
	WaterSpillPipelineChoice PrepareOptionalWaterSpillPipeline(const WaterPipelineRequest& baseRequest,std::shared_ptr<WaterPassPipeline> base,
		std::shared_ptr<const WaterSurfaceUpload> upload,std::span<const std::uint32_t> mesh,std::span<const std::uint32_t> fragment,std::string& reason)
	{
		WaterSpillPipelineChoice choice{std::move(base),upload&&upload->spillBase?upload->spillBase:upload,false};if(!upload||upload->spillNormals.empty()){reason.clear();return choice;}
		for(const auto& row:upload->renderedRows)if(row.spillGeometry&&row.spillGeometry->key.samples!=std::uint32_t(baseRequest.target.color.samples)){reason="Spill raster sample key differs from actual target.";return choice;}
		auto request=baseRequest;request.spillNormals=true;request.meshWords=mesh;request.fragmentWords=fragment;auto optional=PrepareWaterPassPipeline(request,reason);if(!optional)return choice;
		choice.pipeline=std::move(optional);choice.upload=std::move(upload);choice.spillsActive=true;return choice;
	}
}
