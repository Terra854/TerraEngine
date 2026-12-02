// Testing-only source attribution from an upload retained by a completed native
// draw. The caller supplies fence authority; these CPU facts prove no pixels.
#pragma once
#if defined(TERRAENGINE_RUNTIME_MEMORY_SAFETY_VALIDATION)
#include "Renderer/RHI/Vulkan/WaterSpillGeometry.h"
#include "Water/WaterWaveEffectsPublication.h"
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <limits>

namespace TerraEngine::TestSupport::WaterVisible
{
	inline nlohmann::json DescribeCompletedSpillSources(
		const Renderer::Vulkan::WaterSurfaceUpload& upload, const nlohmann::json& nativeToken)
	{
		using Json=nlohmann::json;
		const auto require=[](bool ok,const char* message){if(!ok)throw std::runtime_error(message);};
		const auto world=[](const Scene::WorldPosition& p)->Json{return {
			{"cell",{std::to_string(p.cell.x),std::to_string(p.cell.y),std::to_string(p.cell.z)}},
			{"offsetMetres",{p.offsetMetres.x,p.offsetMetres.y,p.offsetMetres.z}}};};
		const auto time=[](const Water::WaterTime& t)->Json{return {{"epoch",std::to_string(t.epoch)},
			{"tick",std::to_string(t.tick)},{"seconds",t.seconds}};};
		const auto body=[](const Water::WaterPreparedBody& b)->Json{return {
			{"objectId",ToHexString(b.identity.objectId)},{"sceneGeneration",std::to_string(b.identity.sceneGeneration)},
			{"objectGeneration",std::to_string(b.identity.objectGeneration)},{"authoredRevision",std::to_string(b.identity.authoredRevision)},
			{"componentGeneration",std::to_string(b.componentGeneration)},{"transformRevision",std::to_string(b.transformRevision)}};};
		require(upload.publication.current&&upload.renderedRows.size()==upload.preparedBodyRows.size(),"Completed spill upload has no exact Water/row owner.");
		Json result={{"schema","water-completed-spill-sources-v1"},{"nativeToken",nativeToken},
			{"pixelVisibility","Unverified"},{"geometryEvidence","RetainedNativeDrawInput"},
			{"spillRanges",Json::array()},{"sourcePackets",Json::array()}};
		if(!upload.spillBase){for(const auto& r:upload.renderedRows)require(!r.spillGeometry,"Spill row lacks retained base upload.");return result;}
		const auto& base=*upload.spillBase;
		require(base.token==upload.token&&base.publication.current==upload.publication.current&&
			upload.publication.effects&&upload.publication.effects->currentWater==upload.publication.current,
			"Completed spill append has stale base/effects ownership.");
		require(upload.spillNormals.size()==upload.vertices.size()&&base.vertices.size()<=upload.vertices.size()&&base.triangles.size()<=upload.triangles.size(),"Spill append sizes are inconsistent.");
		std::size_t vertexOffset=base.vertices.size(),triangleOffset=base.triangles.size();
		result["baseVertexCount"]=vertexOffset;result["baseTriangleCount"]=triangleOffset;
		for(std::size_t rowIndex=0;rowIndex<upload.renderedRows.size();++rowIndex)
		{
			const auto& row=upload.renderedRows[rowIndex];if(!row.spillGeometry)continue;
			const auto& g=*row.spillGeometry;const auto& p=g.source;
			require(row.body&&row.body==upload.preparedBodyRows[rowIndex]&&p&&p->body==row.body&&
				p->publication==upload.publication.current&&g.key.token==upload.token&&p->field&&row.body->outdoor&&
				row.body->outdoor->waveField==p->field,"Spill geometry does not retain the completed current source.");
			const Water::WaveEffectsBody* effect=nullptr;for(const auto& candidate:upload.publication.effects->bodies)
				if(candidate.body==row.body){require(!effect,"Duplicate effects body.");effect=&candidate;}
			require(effect&&effect->spillsEnabled&&effect->crests==p,"Spill packet is not the current authored effects packet.");
			require(p->time.epoch==upload.token.waterEpoch&&p->time.tick==upload.token.waterTick&&
				p->time.seconds==upload.publication.current->time.seconds&&p->spills.size()==g.actorIds.size()&&
				g.actorIds.size()<=256&&g.alongSegments&&g.alongSegments<=32&&g.lateralSegments&&g.lateralSegments<=16,
				"Spill source phase or bounded actor layout differs.");
			const std::size_t block=(std::size_t(g.alongSegments)+1)*(std::size_t(g.lateralSegments)+1);
			require(g.vertices.size()==g.actorIds.size()*block&&g.normals.size()==g.vertices.size()&&
				vertexOffset+g.vertices.size()<=upload.vertices.size()&&triangleOffset+g.triangles.size()<=upload.triangles.size(),"Spill actor blocks exceed actual append.");
			Json packet={{"bodyIndex",rowIndex},{"body",body(*row.body)},{"time",time(p->time)},
				{"previousTime",time(p->previousTime)},{"elapsedSeconds",p->elapsedSeconds},
				{"diffuseFoamEnabled",p->diffuseFoamEnabled},{"foamInjections",Json::array()},
				{"waveField",{{"anchor",world(p->field->anchor)},{"body",body(*row.body)},
					{"maximumDisplacementMetres",p->field->maximumDisplacementMetres},{"swell",Json::array()},{"wind",Json::array()}}}};
			const auto bands=[](const auto& waves){Json out=Json::array();for(const auto& w:waves){Json rows=Json::array();
				for(const auto& r:w.rows)rows.push_back({{"distanceMetres",r.distanceMetres},{"crossWaveNumber",r.crossWaveNumber},
					{"spatialPhase",r.spatialPhase},{"amplitudeMetres",r.amplitudeMetres},{"amplitudeSlope",r.amplitudeSlope}});
				out.push_back({{"band",unsigned(w.band)},{"angularFrequency",w.angularFrequency},{"alongWaveNumber",w.alongWaveNumber},{"phaseRadians",w.phaseRadians},{"rows",std::move(rows)}});}return out;};
			packet["waveField"]["swell"]=bands(p->field->swell);packet["waveField"]["wind"]=bands(p->field->wind);
			for(const auto& f:p->foam)packet["foamInjections"].push_back({{"probeId",std::to_string(f.probeId)},
				{"position",world(f.position)},{"coverageRatePerSecond",f.coverageRatePerSecond},{"amount",f.amount},{"breakingReasons",unsigned(f.breakingReasons)}});
			std::size_t triangle=0;
			for(std::size_t actor=0;actor<g.actorIds.size();++actor)
			{
				require(g.actorIds[actor]==p->spills[actor].probeId,"Spill actor key differs from source packet.");
				const auto first=triangle;while(triangle<g.triangles.size())
				{
					const auto& local=g.triangles[triangle].indicesAndBody;
					const std::size_t owner=std::size_t(local[0])/block;if(owner!=actor)break;
					for(unsigned c=0;c<3;++c)require(local[c]<g.vertices.size()&&std::size_t(local[c])/block==actor&&
						upload.triangles[triangleOffset+triangle].indicesAndBody[c]==vertexOffset+local[c],"Clipped triangle crosses actor blocks or global append differs.");
					require(upload.triangles[triangleOffset+triangle].indicesAndBody[3]==rowIndex,"Spill primitive has a different body row.");++triangle;
				}
				const auto& a=p->spills[actor];result["spillRanges"].push_back({{"bodyIndex",rowIndex},{"actorId",std::to_string(g.actorIds[actor])},
					{"firstVertex",vertexOffset+actor*block},{"vertexCount",block},{"firstTriangle",triangleOffset+first},{"triangleCount",triangle-first},
					{"position",world(a.position)},{"physicalNormal",{a.physicalNormal.x,a.physicalNormal.y,a.physicalNormal.z}},
					{"travelDirection",{a.travelDirection.x,a.travelDirection.y}},{"radiusMetres",a.radiusMetres},{"halfWidthMetres",a.halfWidthMetres},
					{"physicalHeightMetres",a.physicalHeightMetres},{"wavelengthMetres",a.wavelengthMetres},{"depthMetres",a.depthMetres},
					{"strength",a.strength},{"breakingReasons",unsigned(a.breakingReasons)}});
			}
			require(triangle==g.triangles.size(),"Spill triangles are not ordered within their original actor blocks.");
			result["sourcePackets"].push_back(std::move(packet));vertexOffset+=g.vertices.size();triangleOffset+=g.triangles.size();
		}
		require(vertexOffset==upload.vertices.size()&&triangleOffset==upload.triangles.size(),"Unattributed spill append remains.");
		return result;
	}
}
#endif
