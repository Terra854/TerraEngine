#include "WaterCoastMeasurements.h"
#include "WaterWaveEnvelopeMeasurements.h"
#include "Renderer/Frame/WaterOceanViewPreparation.h"
#include "Water/WaterBreakers.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace TerraEngine::TestSupport::WaterVisible
{
	namespace
	{
		using Json=nlohmann::json;
		void Require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
		Json World(const Scene::WorldPosition& p)
		{
			return {{"cell",{std::to_string(p.cell.x),std::to_string(p.cell.y),std::to_string(p.cell.z)}},
				{"offsetMetres",{p.offsetMetres.x,p.offsetMetres.y,p.offsetMetres.z}}};
		}
		Json Identity(const Water::WaterPreparedBody& b)
		{
			return {{"objectId",ToHexString(b.identity.objectId)},{"sceneGeneration",std::to_string(b.identity.sceneGeneration)},
				{"objectGeneration",std::to_string(b.identity.objectGeneration)},{"authoredRevision",std::to_string(b.identity.authoredRevision)},
				{"componentGeneration",std::to_string(b.componentGeneration)},{"transformRevision",std::to_string(b.transformRevision)}};
		}
		std::int64_t Ordinal(const Json& j)
		{
			Require(j.is_string(),"Coast crest ordinal must be a decimal string.");const auto s=j.get<std::string>();std::int64_t value=0;
			const auto parsed=std::from_chars(s.data(),s.data()+s.size(),value);
			Require(!s.empty()&&parsed.ec==std::errc{}&&parsed.ptr==s.data()+s.size()&&value>=-1000000&&value<=1000000,
				"Coast crest ordinal is invalid or exceeds the bounded phase-label range.");return value;
		}
		Json Sample(const Water::WaterSampleResult& value)
		{
			Json j={{"queryReason",static_cast<unsigned>(value.reason)},{"worldError",static_cast<unsigned>(value.worldError)},
				{"succeeded",value.Succeeded()},{"wet",bool(value.sample)}};
			if(value.sample){const auto& s=*value.sample;j["position"]=World(s.surfacePosition);j["normal"]={s.normal.x,s.normal.y,s.normal.z};
				j["depthMetres"]=s.bottomDepthMetres;j["depthSource"]=static_cast<unsigned>(s.depthSource);j["depthDiagnostic"]=static_cast<unsigned>(s.depthDiagnostic);
				j["depthResource"]={{"assetId",ToHexString(s.depthResource.assetId)},{"generation",std::to_string(s.depthResource.generation)}};
				j["surfaceVelocity"]={s.surfaceVelocityMetresPerSecond.x,s.surfaceVelocityMetresPerSecond.y,s.surfaceVelocityMetresPerSecond.z};}
			return j;
		}
		std::optional<Scene::WorldPosition> Unproject(const Observation& o,double x,double y,double depth)
		{
			glm::dmat4 inverse;for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r)inverse[c][r]=o.upload->view.inverseCurrentRasterViewProjection[c*4+r];
			const auto h=inverse*glm::dvec4(x/o.extent.width*2-1,y/o.extent.height*2-1,depth,1);
			if(!std::isfinite(h.x)||!std::isfinite(h.y)||!std::isfinite(h.z)||!std::isfinite(h.w)||std::abs(h.w)<1e-12)return {};
			const auto p=Scene::ApplyWorldDelta(o.upload->currentReference,{{},glm::dvec3(h)/h.w});return p.Succeeded()?std::optional(p.position):std::nullopt;
		}
		std::optional<double> SectionPhase(const Water::PreparedWave& wave,double x,double z,double seconds,std::int64_t ordinal)
		{
			// Read the retained integral phase at a fixed physical section. Never
			// substitute k(x)*x or relabel a phase crossing as envelope travel.
			if(wave.rows.empty())return {};double spatial=0;
			if(wave.rows.size()==1)spatial=wave.rows[0].crossWaveNumber*x;
			else{
				if(x<wave.rows.front().distanceMetres||x>wave.rows.back().distanceMetres)return {};
				const auto upper=std::upper_bound(wave.rows.begin(),wave.rows.end(),x,[](double value,const auto& row){return value<row.distanceMetres;});
				const auto index=std::min<std::size_t>(std::size_t(upper-wave.rows.begin())-1,wave.rows.size()-2);
				const auto& a=wave.rows[index];const auto& b=wave.rows[index+1];const double span=b.distanceMetres-a.distanceMetres;
				if(!(span>0))return {};const double dx=x-a.distanceMetres;
				spatial=a.spatialPhase+a.crossWaveNumber*dx+.5*(b.crossWaveNumber-a.crossWaveNumber)/span*dx*dx;
			}
			const double result=spatial+wave.alongWaveNumber*z-wave.angularFrequency*seconds+wave.phaseRadians-2*std::numbers::pi*double(ordinal);
			return std::isfinite(result)?std::optional(result):std::nullopt;
		}
		Json Topology(const Observation& o)
		{
			const auto& u=*o.upload;const auto& row=u.renderedRows[0];
			Json out={{"vertexCount",u.vertices.size()},{"triangleCount",u.triangles.size()},
				{"vertices",Json::array()},{"triangles",Json::array()},{"draws",Json::array()}};
			out["baseVertexCount"]=u.spillBase?u.spillBase->vertices.size():u.vertices.size();
			out["baseTriangleCount"]=u.spillBase?u.spillBase->triangles.size():u.triangles.size();
			Require(u.vertices.size()<=131072&&u.triangles.size()<=262144,"Coast native geometry exceeds the original finite ABI caps.");
			for(const auto& v:u.vertices){std::array<std::uint32_t,4> p,s;for(unsigned i=0;i<4;++i){p[i]=std::bit_cast<std::uint32_t>(v.currentPosition[i]);s[i]=std::bit_cast<std::uint32_t>(v.currentSurface[i]);}
				out["vertices"].push_back({{"currentPositionBits",p},{"currentSurfaceBits",s}});}
			for(const auto& t:u.triangles)out["triangles"].push_back(t.indicesAndBody);
			if(!row.oceanGeometry){out["kind"]="FiniteNativeMesh";return out;}
			const auto& g=*row.oceanGeometry;Require(g.state==u.publication.current&&g.body==row.body&&g.reference.frameId==u.token.frameId&&g.topology,
				"Coast topology is not retained by the completed original Water frame.");
			out["kind"]="Ocean";out["geometryOrigin"]=World(g.geometryOrigin);out["localGeometryOrigin"]={g.localGeometryOrigin.x,g.localGeometryOrigin.y,g.localGeometryOrigin.z};
			out["sourceAxes"]={{"origin",World(g.sourceAxes.origin)},{"axisU",{g.sourceAxes.axisU.x,g.sourceAxes.axisU.y}},{"axisV",{g.sourceAxes.axisV.x,g.sourceAxes.axisV.y}}};
			out["conservativeShoreGuardMetres"]=g.conservativeShoreGuardMetres;out["maximumConservativeShoreOcclusionMetres"]=g.maximumConservativeShoreOcclusionMetres;
			out["visibleRefinementBudgetLimited"]=g.visibleRefinementBudgetLimited;out["canonicalVertices"]=Json::array();for(const auto& p:g.canonicalVertices)out["canonicalVertices"].push_back(World(p));
			out["inlandDryRegions"]=Json::array();for(const auto& region:g.inlandDryRegions){
				Require(bool(region.region),"Coast topology has a missing retained inland dry region.");Json outer=Json::array(),holes=Json::array();
				for(const auto& p:region.region->outer.vertices)outer.push_back({p.x,p.y});
				for(const auto& h:region.region->cutouts){Json points=Json::array();for(const auto& p:h.vertices)points.push_back({p.x,p.y});holes.push_back(std::move(points));}
				out["inlandDryRegions"].push_back({{"objectId",ToHexString(region.sourceIdentity.objectId)},
					{"sceneGeneration",std::to_string(region.sourceIdentity.sceneGeneration)},{"objectGeneration",std::to_string(region.sourceIdentity.objectGeneration)},
					{"authoredRevision",std::to_string(region.sourceIdentity.authoredRevision)},{"componentGeneration",std::to_string(region.componentGeneration)},
					{"transformRevision",std::to_string(region.transformRevision)},{"waterlineOrigin",World(region.region->waterlineOrigin)},
					{"outer",std::move(outer)},{"cutouts",std::move(holes)}});}
			for(const auto& d:g.draws)out["draws"].push_back({{"patchIndex",d.patchIndex},{"firstTriangle",d.firstTriangle},{"triangleCount",d.triangleCount},{"boundsMinimum",World(d.boundsMinimum)},{"boundsMaximum",World(d.boundsMaximum)}});
			const auto& t=*g.topology;out["rootOrigin"]=World(t.rootOrigin);out["rootExtentUnits"]=t.rootExtentUnits;out["levels"]=t.levels;
			out["coveredRadiusMetres"]=t.coveredRadiusMetres;out["finestCellMetres"]=t.settings.finestCellMetres;out["plannedPatches"]=Json::array();
			out["gridVertices"]=Json::array();for(const auto& v:t.vertices)out["gridVertices"].push_back({{"x2",v.x2},{"z2",v.z2}});
			out["gridTriangles"]=t.triangles;
			for(const auto& p:t.patches)out["plannedPatches"].push_back({{"x",p.x},{"z",p.z},{"level",p.level},{"firstTriangle",p.firstTriangle},{"triangleCount",p.triangleCount},{"requiresExclusionClip",p.requiresExclusionClip}});
			// Only the issuing certificate can reveal actual camera/requested reach.
			const auto* request=Renderer::ReadOceanPreparedViewRequest(g);
			out["camera"]=request?World(request->camera):Json(nullptr);out["requiredRadiusMetres"]=request?Json(request->requiredRadiusMetres):Json(nullptr);
			out["requestOwnerAvailable"]=bool(request);return out;
		}
	}
	void ValidateCoastMeasurementRequest(const Json& scope)
	{
		if(!scope.contains("coastMeasurements"))return;const auto& j=scope.at("coastMeasurements");
		Require(j.is_object()&&(j.size()==3||(j.size()==4&&j.contains("envelopeRequests")))
			&&j.value("schemaVersion",0)==1&&j.value("fixtureId",std::string{})=="water-coast-measurements-v1",
			"Unknown Coast measurement request.");
		const auto& keys=j.at("crestKeys");Require(keys.is_array()&&keys.size()<=32,"Coast crest cohort exceeds32 conserved keys.");
		for(const auto& key:keys){Require(key.is_object()&&key.size()==5&&key.contains("band")&&key.contains("componentIndex")&&key.contains("ordinal")&&key.contains("alongshoreMetres")&&key.contains("sectionCrossShoreMetres"),"Coast crest key has unknown/missing fields.");
			Require(key.at("band")=="Swell"||key.at("band")=="Wind","Unsupported Coast band.");
			Require(key.at("componentIndex").is_number_unsigned()&&key.at("componentIndex").get<std::uint64_t>()<64,"Invalid Coast component index.");(void)Ordinal(key.at("ordinal"));
			for(const auto* name:{"alongshoreMetres","sectionCrossShoreMetres"})Require(key.at(name).is_number()&&std::isfinite(key.at(name).get<double>())&&std::abs(key.at(name).get<double>())<=1000000,"Invalid finite Coast section.");}
		ValidateEnvelopeRequests(j);
	}
	std::optional<Json> DescribeCoastMeasurements(const FrozenScope& scope,const Observation& o,const Json& nativeToken)
	{
		if(!scope.document.contains("coastMeasurements"))return {};ValidateCoastMeasurementRequest(scope.document);
		Require(o.upload==scope.upload&&o.upload&&o.upload->publication.current&&o.upload->preparedBodyRows.size()==1
			&&o.upload->renderedRows.size()==1&&o.upload->bodies.size()==1&&o.samples==VK_SAMPLE_COUNT_1_BIT
			&&o.requestedPixels==scope.pixels&&o.records.size()==scope.pixels.size()
			&&o.submission.token==o.upload->token&&MatchesCompletion(o.submission,o.submission),"Coast observation does not match the completed original cohort.");
		const auto& u=*o.upload;const auto& water=*u.publication.current;const auto body=u.preparedBodyRows[0];Require(bool(body),"Missing Coast body.");
		Json out={{"schemaVersion",1},{"fixtureId","water-coast-measurements-v1"},{"grading","Unverified"},
			{"nativeToken",nativeToken},{"body",Identity(*body)},{"sampledParity",Json::array()},{"phaseAnchors",Json::array()},
			{"groupTravel",{{"status","Unverified"},{"reason","No measured envelope supplied by this phase observer."}}},
			{"visibleSpill",{{"status","Unverified"},{"reason","Original depth-normal witness does not measure a spill carrier."}}},
			{"foam",{{"status","Unverified"},{"reason","Original depth-normal witness does not measure foam attribution."}}}};
		out["waterStamp"]={{"sceneGeneration",std::to_string(water.sceneGeneration)},{"publicationRevision",std::to_string(water.publicationRevision)},
			{"epoch",std::to_string(water.time.epoch)},{"tick",std::to_string(water.time.tick)},{"secondsBits",std::to_string(std::bit_cast<std::uint64_t>(water.time.seconds))}};
		out["topology"]=Topology(o);
		for(std::size_t i=0;i<o.records.size();++i){const auto& r=o.records[i];const auto pixel=o.requestedPixels[i];const auto& identity=u.bodies[0].nativeIdentity;
			const bool correlated=Correlates(r,u.token,pixel,0,1)&&r.identity[1]==identity[1]&&r.identity[2]==identity[2]&&r.identity[3]==identity[3]&&r.identity[0]<u.triangles.size();
			const bool spill=correlated&&u.spillBase&&r.identity[0]>=u.spillBase->triangles.size();
			Json row={{"recordIndex",i},{"pixel",{pixel.x,pixel.y}},{"identity",r.identity},{"primitiveId",r.identity[0]},
				{"nativeWaterCorrelated",correlated},{"nativeDepth",r.positionNativeDepth[3]},{"gpuNormal",{r.normalShaderDepth[0],r.normalShaderDepth[1],r.normalShaderDepth[2]}},
				{"cpuSample",nullptr},{"rayNear",nullptr},{"rayFar",nullptr},{"queryPosition",nullptr}};
			row["nativeSurfaceKind"]=correlated?(spill?"SpillCrest":"PrimarySurface"):"Unverified";
			row["parityDomain"]=spill?"SpillFullNormalSidecarNotPrimaryField":"PrimarySampledSurface";
			row["foamVertexEvidence"]="Unverified";
			if(correlated){const auto& triangle=u.triangles[r.identity[0]].indicesAndBody;bool valid=true,positive=true,zero=true;
				for(unsigned corner=0;corner<3;++corner){if(triangle[corner]>=u.vertices.size()){valid=false;break;}const float weight=u.vertices[triangle[corner]].currentSurface[3];
					valid=valid&&std::isfinite(weight);positive=positive&&weight>1;zero=zero&&weight==1;}
				// Preserve actual uploaded attribute facts for this surviving native
				// primitive. This is not a GPU foam-value or optical pixel readback.
				if(valid&&positive)row["foamVertexEvidence"]="AllThreeUploadedVertexWeightsPositive";
				else if(valid&&zero)row["foamVertexEvidence"]="AllThreeUploadedVertexWeightsZero";}
			const auto near=Unproject(o,pixel.x+.5,pixel.y+.5,0),far=Unproject(o,pixel.x+.5,pixel.y+.5,1);
			if(near)row["rayNear"]=World(*near);if(far)row["rayFar"]=World(*far);
			row["meanSeaPlaneCpuSample"]=nullptr;row["meanSeaPlaneQueryPosition"]=nullptr;
			if(near&&far&&body->outdoor&&body->outdoor->ocean){
				const auto a=Scene::LocalizeWorldPosition(*near,u.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				const auto b=Scene::LocalizeWorldPosition(*far,u.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				const auto level=Scene::LocalizeWorldPosition(body->outdoor->ocean->seaLevel,u.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				if(a.Succeeded()&&b.Succeeded()&&level.Succeeded()&&a.offsetMetres.y!=b.offsetMetres.y){
					const double t=(level.offsetMetres.y-a.offsetMetres.y)/(b.offsetMetres.y-a.offsetMetres.y);
					if(std::isfinite(t)&&t>=0&&t<=1){const auto p=Scene::ApplyWorldDelta(u.currentReference,{{},a.offsetMetres+(b.offsetMetres-a.offsetMetres)*t});
						if(p.Succeeded()){row["meanSeaPlaneQueryPosition"]=World(p.position);row["meanSeaPlaneCpuSample"]=Sample(Water::SampleWaterSurfaceBody(water,body->identity,p.position));}}}
			}
			if(correlated){const auto p=Unproject(o,std::bit_cast<float>(r.rasterFrame[0]),std::bit_cast<float>(r.rasterFrame[1]),r.positionNativeDepth[3]);
				if(p){row["queryPosition"]=World(*p);row["cpuSample"]=Sample(Water::SampleWaterSurfaceBody(water,body->identity,*p));}}
			// A non-WATR pixel can be dry, occluded, another material, or unobserved.
			// Preserve the actual row and ray; never label every missing fragment dry.
			row["coverageDecision"]=correlated?"ObservedWater":"UnverifiedNonWaterOrOccluded";out["sampledParity"].push_back(std::move(row));}
		const auto field=body->outdoor?body->outdoor->waveField:nullptr;out["waveField"]=nullptr;
		if(field){out["waveField"]={{"bodyIdentity",Identity(*body)},{"componentGeneration",std::to_string(field->componentGeneration)},
			{"transformRevision",std::to_string(field->transformRevision)},{"anchor",World(field->anchor)},
			{"depthResource",body->outdoor->shoreDepth?Json{{"assetId",ToHexString(body->outdoor->shoreDepth->identity.assetId)},{"generation",std::to_string(body->outdoor->shoreDepth->identity.generation)}}:Json(nullptr)}};
			Json components=Json::array();for(const auto* waves:{&field->swell,&field->wind})for(const auto& w:*waves){Json rows=Json::array();for(const auto& r:w.rows)rows.push_back({r.distanceMetres,r.depthMetres,r.crossWaveNumber,r.spatialPhase,r.amplitudeMetres,r.amplitudeSlope});
				components.push_back({{"band",w.band==Water::WaveBand::Swell?"Swell":"Wind"},{"angularFrequency",w.angularFrequency},{"alongWaveNumber",w.alongWaveNumber},{"phaseRadians",w.phaseRadians},{"rows",std::move(rows)}});}
			out["waveField"]["preparedComponents"]=std::move(components);}
		out["envelopeRows"]=DescribeMeasuredEnvelopes(water,*body,scope.document.at("coastMeasurements"));
		if(!out["envelopeRows"].empty())out["groupTravel"]["reason"]="Measured envelope samples emitted; timed native-frame travel requires independent grading.";
		for(const auto& key:scope.document.at("coastMeasurements").at("crestKeys")){
			Json a={{"key",key},{"status","Unavailable"},{"observedNativeRecordIndex",nullptr},{"nativeWitnessKind","Unverified"},
				{"projectedPhasePixel",nullptr},{"sectionPhaseResidualRadians",nullptr}};
			Water::WaterCrestPhaseKey k;k.band=key.at("band")=="Swell"?Water::WaveBand::Swell:Water::WaveBand::Wind;
			k.componentIndex=key.at("componentIndex");k.ordinal=Ordinal(key.at("ordinal"));k.alongshoreMetres=key.at("alongshoreMetres");
			const auto observed=Water::ObserveWaterCrestPhase(u.publication.current,body,water.time,k);a["reason"]=static_cast<unsigned>(observed.reason);
			if(observed.observation){const auto& value=*observed.observation;const auto& band=k.band==Water::WaveBand::Swell?field->swell:field->wind;const auto& component=band[k.componentIndex];
				a["status"]="CpuPhaseObserved";a["phasePosition"]=World(value.phasePosition);a["phaseGradient"]={value.phaseGradient.x,value.phaseGradient.y};
				a["wavelengthMetres"]=value.wavelengthMetres;a["componentAmplitudeMetres"]=value.componentAmplitudeMetres;a["componentSteepness"]=value.componentSteepness;
				a["angleToCrossShoreNormalRadians"]=value.angleToCrossShoreNormalRadians;a["phaseResidualRadians"]=value.phaseResidualRadians;a["angularFrequency"]=component.angularFrequency;
				a["normalPhaseSpeedMetresPerSecond"]=value.normalPhaseSpeedMetresPerSecond;
				const double x=key.at("sectionCrossShoreMetres");const auto residual=SectionPhase(component,x,k.alongshoreMetres,water.time.seconds,k.ordinal);if(residual)a["sectionPhaseResidualRadians"]=*residual;
				auto section=Scene::ApplyWorldDelta(field->anchor,{{},{x,0,k.alongshoreMetres}});
				if(section.Succeeded()){const auto& level=body->outdoor->ocean?body->outdoor->ocean->seaLevel:body->boundary->waterlineOrigin;
					section.position.cell.y=level.cell.y;section.position.offsetMetres.y=level.offsetMetres.y;a["sectionSurface"]=Sample(Water::SampleWaterSurfaceBody(water,body->identity,section.position));}
				a["surface"]=Sample(Water::WaterSampleResult{.sample=value.surface});
				const auto local=Scene::LocalizeWorldPosition(value.surface.surfacePosition,u.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				if(local.Succeeded()){glm::dmat4 matrix;for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r)matrix[c][r]=u.view.currentRasterViewProjection[c*4+r];
					const auto h=matrix*glm::dvec4(local.offsetMetres,1);if(std::isfinite(h.w)&&h.w>0){const auto ndc=glm::dvec3(h)/h.w;const double px=(ndc.x+1)*o.extent.width*.5,py=(ndc.y+1)*o.extent.height*.5;
						if(std::isfinite(px)&&std::isfinite(py)&&ndc.z>=0&&ndc.z<=1&&px>=0&&py>=0&&px<o.extent.width&&py<o.extent.height){a["projectedPhasePixel"]={px,py};
							for(std::size_t i=0;i<o.requestedPixels.size();++i)if(o.requestedPixels[i]==Pixel{std::uint32_t(px),std::uint32_t(py)}&&out["sampledParity"][i]["nativeWaterCorrelated"]==true){a["observedNativeRecordIndex"]=i;a["nativeWitnessKind"]="SameProjectedPixelOnly";break;}}}}
			}
			out["phaseAnchors"].push_back(std::move(a));}
		return out;
	}
}
