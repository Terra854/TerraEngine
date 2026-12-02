#include "Renderer/RHI/Vulkan/WaterSpillGeometry.h"
#include "WaterSpillValidation.h"
#include <glm/geometric.hpp>
#include <algorithm>
#include <cmath>
namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		bool Scope(const WaterSpillViewKey& a,const WaterSpillViewKey& b)
		{return a.lifecycle==b.lifecycle&&a.view==b.view&&a.width==b.width&&a.height==b.height&&a.samples==b.samples
			&&a.token.rendererGeneration==b.token.rendererGeneration&&a.token.backendGeneration==b.token.backendGeneration
			&&a.token.viewId==b.token.viewId&&a.token.targetGeneration==b.token.targetGeneration&&a.token.waterEpoch==b.token.waterEpoch;}
	}
	WaterSpillGeometryResult PrepareWaterSpillGeometry(std::shared_ptr<const Water::WaveCrestFoamPacket> packet,const WaterSpillViewKey& key,
		const WaterSpillAcceptedPrevious& accepted,std::uint32_t along,std::uint32_t lateral)
	{
		WaterSpillGeometryResult out;
		if(!packet||!packet->publication||!packet->body||!packet->field||!packet->body->outdoor||packet->body->outdoor->waveField!=packet->field
			||!key.token.frameId||!key.token.rendererGeneration||!key.token.backendGeneration||!key.token.viewId||!key.token.targetGeneration||!key.width||!key.height||(key.samples!=1&&key.samples!=4)
			||!key.lifecycle.projectGeneration||key.lifecycle.rendererSessionGeneration!=key.token.rendererGeneration||key.lifecycle.backendResourceGeneration!=key.token.backendGeneration||!key.view.lifetimeGeneration
			||!along||along>32||!lateral||lateral>16||packet->spills.size()>256)return out;
		if(key.token.publicationRevision!=packet->publication->publicationRevision||key.token.waterEpoch!=packet->time.epoch||key.token.waterTick!=packet->time.tick
			||packet->publication->time.epoch!=packet->time.epoch||packet->publication->time.tick!=packet->time.tick||packet->publication->time.seconds!=packet->time.seconds){out.reason=WaterSpillGeometryReason::Stale;return out;}
		auto geometry=std::make_shared<WaterSpillGeometry>();geometry->key=key;geometry->source=packet;geometry->alongSegments=along;geometry->lateralSegments=lateral;
		geometry->origin=packet->spills.empty()?packet->field->anchor:packet->spills.front().position;
		const SpillValidation::TriangleGate gate(*packet->body,packet->time,geometry->origin);
		std::vector<SpillValidation::Vertex> actual;
		std::vector<std::optional<Water::WaveSpillVertex>> samples(std::size_t(along+1)*(lateral+1));
		for(const auto& actor:packet->spills)
		{
			// Reuse immutable lateral samples while preserving the original u-major upload.
			if(!Water::SampleWaveSpillGrid(*packet,actor,along,lateral,samples))return out;
			geometry->actorIds.push_back(actor.probeId);const auto base=std::uint32_t(geometry->vertices.size());
			for(std::uint32_t u=0;u<=along;++u)for(std::uint32_t v=0;v<=lateral;++v)
			{
				WaterDraft::WaterVertexGpu vertex{};WaterSpillNormalGpu normal{};Scene::WorldPosition world{};
				const auto& sample=samples[std::size_t(u)*(lateral+1)+v];
				if(sample){const auto local=Scene::LocalizeWorldPosition(sample->position,geometry->origin,8192);if(!local.Succeeded()){out.reason=WaterSpillGeometryReason::UnsafeRange;return out;}
					vertex.currentPosition={float(local.offsetMetres.x),float(local.offsetMetres.y),float(local.offsetMetres.z),1};// Packed coverage keeps the current primary 48-byte foam ABI.
					// Spill normals have their own buffer. The primary gradient
					// slots carry this ribbon's continuous foam coordinates.
					vertex.currentSurface={float(u)/along,2.f*float(v)/lateral-1.f,0,1+float(std::clamp(sample->diffuseCoverage,0.0,1.0))};normal.normalAndValid={float(sample->normal.x),float(sample->normal.y),float(sample->normal.z),1};
					const auto quantized=Scene::ApplyWorldDelta(geometry->origin,{{},{vertex.currentPosition[0],vertex.currentPosition[1],vertex.currentPosition[2]}});if(!quantized.Succeeded()){out.reason=WaterSpillGeometryReason::UnsafeRange;return out;}world=quantized.position;}
				geometry->vertices.push_back(vertex);geometry->normals.push_back(normal);actual.push_back(vertex.currentPosition[3]==1?gate.Qualify(world):SpillValidation::Vertex{});
			}
			const auto add=[&](std::uint32_t a,std::uint32_t b,std::uint32_t c){if(geometry->vertices[a].currentPosition[3]!=1||geometry->vertices[b].currentPosition[3]!=1||geometry->vertices[c].currentPosition[3]!=1)return;
				if(gate.Accept({actual[a],actual[b],actual[c]}))geometry->triangles.push_back({{a,b,c,0}});};
			for(std::uint32_t u=0;u<along;++u)for(std::uint32_t v=0;v<lateral;++v){const auto a=base+u*(lateral+1)+v,b=a+lateral+1;add(a,b,a+1);add(a+1,b,b+1);}
		}
		const auto& prior=accepted.geometry;
		const bool compatible=prior&&accepted.acceptedNativeFrameId==prior->key.token.frameId&&key.previousAcceptedNativeFrameId==accepted.acceptedNativeFrameId
			&&accepted.acceptedNativeFrameId<key.token.frameId&&Scope(key,prior->key)&&prior->source&&prior->source->field==packet->field
			&&prior->source->body==packet->body&&prior->source->time.tick<=packet->time.tick&&prior->source->time.seconds<=packet->time.seconds
			&&prior->alongSegments==along&&prior->lateralSegments==lateral&&prior->actorIds==geometry->actorIds&&prior->vertices.size()==geometry->vertices.size()
			&&prior->triangles.size()==geometry->triangles.size()&&std::equal(prior->triangles.begin(),prior->triangles.end(),geometry->triangles.begin(),[](const auto& a,const auto& b){return a.indicesAndBody==b.indicesAndBody;});
		if(compatible){geometry->previousQualified=true;geometry->previousSource=prior->source;geometry->previousKey=prior->key;geometry->previousOrigin=prior->origin;for(std::size_t i=0;i<geometry->vertices.size();++i)if(geometry->vertices[i].currentPosition[3]==1&&prior->vertices[i].currentPosition[3]==1)geometry->vertices[i].previousPosition=prior->vertices[i].currentPosition;}
		out.reason=WaterSpillGeometryReason::None;out.geometry=geometry;return out;
	}
}
