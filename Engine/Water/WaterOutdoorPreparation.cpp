#include "Water/WaterOutdoorPreparation.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <glm/geometric.hpp>
namespace TerraEngine::Water
{
	namespace
	{
		int CompareY(const Scene::WorldPosition& a,const Scene::WorldPosition& b) noexcept
		{
			return a.cell.y<b.cell.y ? -1 : (a.cell.y>b.cell.y ? 1 : (a.offsetMetres.y<b.offsetMetres.y ? -1 : (a.offsetMetres.y>b.offsetMetres.y ? 1 : 0)));
		}
		// Keep geometric slope and wave slope in the same world-XZ basis.
		// Sampled elevation moves the top only. The authored floor is fixed.
		bool ApplyWave(WaterStillSample& sample, const WaterPreparedWaveField* field,
			const Scene::WorldPosition& point, const glm::dvec2& depthGradient, std::optional<WaveSample>* evaluatedWave) noexcept
		{
			if (!field)
				return true;
			if (!field->meanCurrentEnabled)
				sample.meanCurrentMetresPerSecond = glm::dvec3(0.0);
			if (!field->HasDisplacement())
				return true;
			const auto wave = SampleWaterWaveField(*field, point, sample.time, sample.bottomDepthMetres, depthGradient);
			if (!wave.Succeeded() || sample.normal.y <= 0.0)
				return false;
			const auto elevation = Scene::ApplyWorldDelta(sample.surfacePosition, {{}, {0.0, wave.value->heightMetres, 0.0}});
			if (!elevation.Succeeded())
				return false;
			sample.surfacePosition = elevation.position;
			const glm::dvec2 slope{-sample.normal.x / sample.normal.y, -sample.normal.z / sample.normal.y};
			const auto displacedSlope = slope + wave.value->heightGradient;
			sample.normal = glm::normalize(glm::dvec3(-displacedSlope.x, 1.0, -displacedSlope.y));
			sample.surfaceVelocityMetresPerSecond.y = wave.value->verticalVelocityMetresPerSecond;
			if(evaluatedWave)*evaluatedWave=*wave.value;
			return true;
		}
		bool CommonIdentity(const WaterPreparedBody& body) noexcept
		{
			return body.identity.objectId!=EMPTY_UUID&&body.identity.sceneGeneration&&body.identity.objectGeneration&&body.identity.authoredRevision&&body.componentGeneration;
		}
	}
	WaterOutdoorPreparationResult PrepareWaterOutdoorBody(const WaterPreparedBody& source,const WaterOutdoorAuthoredInput& authored,
		const Scene::WorldPosition& owner,std::shared_ptr<const WaterShoreDepthInput> resolvedDepth)
	{
		WaterOutdoorPreparationResult result;
		if(!CommonIdentity(source)) { result.reason=WaterOutdoorReason::InvalidIdentity;return result; }
		if(authored.preset!=WaterPreset::Lake&&authored.preset!=WaterPreset::River&&authored.preset!=WaterPreset::Ocean) { result.reason=WaterOutdoorReason::UnsupportedPreset;return result; }
		if(!std::isfinite(authored.boundary.bottomDepthMetres)||authored.boundary.bottomDepthMetres<=0||source.resources.size()>64)
		{ result.reason=WaterOutdoorReason::InvalidValue;return result; }
		const auto normalized=Scene::NormalizeWorldPosition(owner);
		if(!normalized.Succeeded()) { result.reason=WaterOutdoorReason::WorldCoordinateFailure;result.worldError=normalized.error;return result; }
		auto data=std::make_shared<WaterPreparedOutdoorBody>();data->identity=source.identity;data->componentGeneration=source.componentGeneration;
		data->transformRevision=source.transformRevision;data->preset=authored.preset;data->uniformBottomDepthMetres=authored.boundary.bottomDepthMetres;
		if(authored.preset==WaterPreset::River)
		{
			// The real strip already supplies per-triangle authored depth. A
			// separate grid override is deliberately unsupported, never half-used.
			if(authored.shoreDepthAsset!=EMPTY_UUID||resolvedDepth) { result.reason=WaterOutdoorReason::UnsupportedRiverDepthOverride;return result; }
			const auto river=PrepareAuthoredWaterRiver(authored.river,authored.boundary,normalized.position);
			if(!river.Succeeded()) { result.reason=WaterOutdoorReason::GeometryRejected;result.riverReason=river.reason;result.geometryReason=river.geometryReason;result.worldError=river.worldError;return result; }
			data->river=river.river;data->boundary=river.river->footprint;
		}
		else if(authored.preset==WaterPreset::Lake)
		{
			if(authored.boundary.outer.vertices.empty()) { result.reason=WaterOutdoorReason::GeometryRejected;result.geometryReason=WaterGeometryReason::InvalidRing;return result; }
			const auto boundary=PrepareWaterBoundary(authored.boundary,normalized.position);
			if(!boundary.Succeeded()) { result.reason=WaterOutdoorReason::GeometryRejected;result.geometryReason=boundary.reason;result.worldError=boundary.worldError;return result; }
			data->boundary=boundary.boundary;
		}
		else
		{
			// Canonical rings use the same yaw as authored Lake/Pool contours.
			if(!std::isfinite(authored.boundary.yawRadians)||!std::isfinite(authored.boundary.waterlineMetres)) { result.reason=WaterOutdoorReason::InvalidValue;return result; }
			if(authored.oceanExclusions.size()>kMaximumWaterBoundaryCutouts) { result.reason=WaterOutdoorReason::GeometryRejected;result.oceanReason=WaterOceanReason::InputBudget;return result; }
			std::size_t vertices=0;for(const auto& ring:authored.oceanExclusions) { if(ring.vertices.size()>kMaximumWaterBoundaryVertices-vertices) { result.reason=WaterOutdoorReason::GeometryRejected;result.oceanReason=WaterOceanReason::InputBudget;return result; }vertices+=ring.vertices.size(); }
			const auto sea=Scene::ApplyWorldDelta(normalized.position,{{},{0,authored.boundary.waterlineMetres,0}});
			if(!sea.Succeeded()) { result.reason=WaterOutdoorReason::WorldCoordinateFailure;result.worldError=sea.error;return result; }
			std::vector<WaterOceanExclusionInput> exclusions;exclusions.reserve(authored.oceanExclusions.size());
			const double c=std::cos(authored.boundary.yawRadians),s=std::sin(authored.boundary.yawRadians);
			for(const auto& ring:authored.oceanExclusions)
			{
				WaterOceanExclusionInput input;input.anchor=sea.position;input.ring=ring;
				for(auto& p:input.ring.vertices) p={c*p.x+s*p.y,-s*p.x+c*p.y};exclusions.push_back(std::move(input));
			}
			const auto ocean=PrepareWaterOceanBoundary(sea.position,exclusions);
			if(!ocean.Succeeded()) { result.reason=WaterOutdoorReason::GeometryRejected;result.oceanReason=ocean.reason;result.geometryReason=ocean.geometryReason;result.worldError=ocean.worldError;return result; }
			data->ocean=ocean.boundary;
		}
		if(authored.shoreDepthAsset!=EMPTY_UUID)
		{
			if(!resolvedDepth) { result.reason=WaterOutdoorReason::MissingDepthResource;return result; }
			if(resolvedDepth->identity.assetId!=authored.shoreDepthAsset||!resolvedDepth->identity.generation
				||std::find(source.resources.begin(),source.resources.end(),resolvedDepth->identity)==source.resources.end())
			{ result.reason=WaterOutdoorReason::DepthResourceMismatch;return result; }
			const auto depth=PrepareWaterShoreDepth(*resolvedDepth);
			if(!depth.Succeeded()) { result.reason=WaterOutdoorReason::DepthRejected;result.depthReason=depth.reason;result.worldError=depth.worldError;return result; }
			data->shoreDepth=depth.field;
		}
		else if(resolvedDepth) { result.reason=WaterOutdoorReason::DepthResourceMismatch;return result; }
		// Authored stillness and zero mean flow are independent. Preserve a
		// separate typed state even when there are no active ambient bands.
		WaterWaveFieldInput waveInput;
		const auto& authoredWaves = authored.waves;
		waveInput.swell = authoredWaves.swellEnabled ? std::span<const WaveSource>(authoredWaves.swell) : std::span<const WaveSource>{};
		waveInput.wind = authoredWaves.windEnabled ? std::span<const WaveSource>(authoredWaves.wind) : std::span<const WaveSource>{};
		waveInput.referenceDepthMetres = authoredWaves.referenceDepthMetres;
		waveInput.uniformDepthMetres = data->uniformBottomDepthMetres;
		waveInput.limits = authoredWaves.limits;
		waveInput.still = authoredWaves.still;
		waveInput.meanCurrentEnabled = authoredWaves.meanCurrentEnabled;
		if (data->shoreDepth && !data->shoreDepth->waveAttenuation.empty())
			waveInput.waveAttenuation = data->shoreDepth;
		const auto waveOrigin = data->ocean ? data->ocean->seaLevel
			: (data->river ? data->river->anchor : data->boundary->waterlineOrigin);
		// A checked parallel-contour field provides the exact cross-shore
		// distances. Arbitrary 2D bathymetry still supplies depth/taper, but
		// does not claim the one-dimensional propagation solver bent waves.
		std::vector<WaveDepthRow> depthRows;
		bool parallelContours = false;
		if (const auto& depth = data->shoreDepth; depth && !authoredWaves.still)
		{
			parallelContours = depth->width > 1u;
			for (std::uint32_t x = 0; x < depth->width && parallelContours; ++x)
			{
				const auto physicalDepth = depth->depthMetres[x];
				if (!(physicalDepth > 0.0))
				{
					parallelContours = false;
					break;
				}
				for (std::uint32_t z = 0; z < depth->height; ++z)
				{
					const auto index = std::size_t(z) * depth->width + x;
					if ((!depth->valid.empty() && !depth->valid[index]) || depth->depthMetres[index] != physicalDepth)
					{
						parallelContours = false;
						break;
					}
				}
				if (parallelContours)
					depthRows.push_back({double(x) * depth->sampleSpacingMetres.x, physicalDepth});
			}
		}
		if (parallelContours)
			waveInput.crossShoreDepth = depthRows;
		const auto wave = PrepareWaterWaveField(source, parallelContours ? data->shoreDepth->origin : waveOrigin, waveInput);
		if (!wave.Succeeded())
		{
			result.reason = WaterOutdoorReason::WavePreparationRejected;
			return result;
		}
		data->waveField = *wave.value;
		if (data->ocean && data->waveField->maximumAttenuationEdgeMetres > 0 &&
			data->waveField->maximumAttenuationEdgeMetres < std::numbers::sqrt2 / 16.0)
		{
			// The finest supported native ocean leaf cannot resolve these
			// authored features. Reject the candidate instead of fading it out.
			result.reason = WaterOutdoorReason::WaveBudgetExceeded;
			return result;
		}
		if (data->boundary && data->waveField->HasDisplacement())
		{
			// Only active finite bodies allocate a refined immutable mesh.
			const auto refined = PrepareWaterWaveMesh(*data->boundary, data->river.get(), *data->waveField, source.quality.waveTriangleBudget);
			if (refined.reason != WaterWaveMeshReason::None || !refined.mesh)
			{
				// An authored work limit is distinct from a malformed wave field.
				result.reason = refined.reason == WaterWaveMeshReason::BudgetExceeded
					? WaterOutdoorReason::WaveBudgetExceeded : WaterOutdoorReason::WavePreparationRejected;
				return result;
			}
			data->waveMesh = refined.mesh;
		}
		if(data->preset!=WaterPreset::Ocean)
		{
			Scene::WorldPosition origin;glm::dvec3 minimum{},maximum{};
			if(data->river)
			{
				origin=data->river->anchor;bool first=true;
				for(const auto& vertex:data->river->vertices)
				{
					auto low=vertex.positionMetres;low.y-=vertex.bottomDepthMetres;
					if(first) { minimum=low;maximum=vertex.positionMetres;first=false; }
					else { minimum=glm::min(minimum,low);maximum=glm::max(maximum,vertex.positionMetres); }
				}
			}
			else
			{
				origin=data->boundary->waterlineOrigin;double maximumDepth=data->uniformBottomDepthMetres;
				if (data->shoreDepth) maximumDepth = std::max(maximumDepth, data->shoreDepth->maximumCoveredDepthMetres);
				minimum={data->boundary->minimumMetres.x,-maximumDepth,data->boundary->minimumMetres.y};
				maximum={data->boundary->maximumMetres.x,0,data->boundary->maximumMetres.y};
			}
			minimum.y -= data->waveField->maximumDisplacementMetres;
			maximum.y += data->waveField->maximumDisplacementMetres;
			const auto low=Scene::ApplyWorldDelta(origin,{{},minimum}),high=Scene::ApplyWorldDelta(origin,{{},maximum});
			if(!low.Succeeded()||!high.Succeeded()) { result.reason=WaterOutdoorReason::WorldCoordinateFailure;result.worldError=!low.Succeeded()?low.error:high.error;return result; }
			data->hasFiniteBounds=true;data->boundsMinimum=low.position;data->boundsMaximum=high.position;
		}
		auto body=std::make_shared<WaterPreparedBody>(source);body->boundary=data->boundary;body->outdoor=std::move(data);result.body=std::move(body);return result;
	}
	bool MatchesWaterOutdoorBody(const WaterPreparedBody& body) noexcept
	{
		if(!CommonIdentity(body)||!body.outdoor) return false;
		const auto& data=*body.outdoor;
		if(data.identity!=body.identity||data.componentGeneration!=body.componentGeneration||data.transformRevision!=body.transformRevision
			||data.boundary!=body.boundary||!std::isfinite(data.uniformBottomDepthMetres)||data.uniformBottomDepthMetres<=0) return false;
		if(data.hasFiniteBounds!=(data.preset!=WaterPreset::Ocean)) return false;
		if (data.waveField && (data.waveField->identity != body.identity || data.waveField->componentGeneration != body.componentGeneration
			|| data.waveField->transformRevision != body.transformRevision)) return false;
		if(data.shoreDepth&&(data.shoreDepth->identity.assetId==EMPTY_UUID||!data.shoreDepth->identity.generation
			||std::find(body.resources.begin(),body.resources.end(),data.shoreDepth->identity)==body.resources.end())) return false;
		switch(data.preset)
		{
		case WaterPreset::Lake:return data.boundary&&!data.river&&!data.ocean;
		case WaterPreset::River:return data.boundary&&data.river&&data.river->footprint==data.boundary&&!data.ocean&&!data.shoreDepth;
		case WaterPreset::Ocean:return !data.boundary&&!data.river&&data.ocean;
		default:return false;
		}
	}
	WaterSampleResult SampleWaterOutdoorBody(const WaterPreparedBody& body,const WaterTime& time,const Scene::WorldPosition& position,WaterSampleDomain domain) noexcept
	{
		return SampleWaterOutdoorBody(body,time,position,domain,nullptr);
	}
	WaterSampleResult SampleWaterOutdoorBody(const WaterPreparedBody& body,const WaterTime& time,const Scene::WorldPosition& position,WaterSampleDomain domain,std::optional<WaveSample>* evaluatedWave) noexcept
	{
		if(evaluatedWave)evaluatedWave->reset();
		std::optional<WaveSample> wave;
		WaterSampleResult result;
		if(!MatchesWaterOutdoorBody(body)||!time.epoch||!std::isfinite(time.seconds)||time.seconds<0
			||(domain!=WaterSampleDomain::Surface&&domain!=WaterSampleDomain::Volume)) { result.reason=WaterGeometryReason::InvalidSurfaceState;return result; }
		if(!body.enabled) return result;
		const auto point=Scene::NormalizeWorldPosition(position);
		if(!point.Succeeded()) { result.reason=WaterGeometryReason::WorldCoordinateFailure;result.worldError=point.error;return result; }
		const auto& data=*body.outdoor;WaterStillSample sample;sample.identity=body.identity;sample.time=time;
		if(data.preset==WaterPreset::River)
		{
			const auto river=SampleWaterRiver(*data.river,point.position,WaterSampleDomain::Surface);
			if(river.reason!=WaterRiverReason::None) { result.reason=river.reason==WaterRiverReason::WorldCoordinateFailure ? WaterGeometryReason::WorldCoordinateFailure : WaterGeometryReason::InvalidSurfaceState;result.riverReason=river.reason;result.worldError=river.worldError;return result; }
			if(!river.sample.wet) return result;
			sample.surfacePosition=river.sample.surfacePosition;sample.normal=river.sample.normal;
			sample.meanCurrentMetresPerSecond=river.sample.meanCurrentMetresPerSecond;sample.bottomDepthMetres=river.sample.bottomDepthMetres;
			sample.depthSource=WaterDepthSource::Authored;sample.depthDiagnostic=WaterDepthDiagnostic::None;sample.depthFromRiverGeometry=true;
			if (!ApplyWave(sample, data.waveField.get(), point.position, {}, evaluatedWave?&wave:nullptr))
			{
				result.reason = WaterGeometryReason::InvalidSurfaceState;
				return result;
			}
			if (domain == WaterSampleDomain::Volume && CompareY(point.position, sample.surfacePosition) > 0)
				return result;
			if(evaluatedWave)*evaluatedWave=wave;
			result.sample=sample;return result;
		}
		Scene::WorldPosition waterline;
		if(data.preset==WaterPreset::Lake)
		{
			const auto footprint=ClassifyWaterFootprint(*data.boundary,point.position);
			if(!footprint.Succeeded()) { result.reason=footprint.reason;result.worldError=footprint.worldError;return result; }if(!footprint.wet) return result;
			waterline=data.boundary->waterlineOrigin;
		}
		else
		{
			const auto wet=ClassifyWaterOcean(*data.ocean,point.position);
			if(wet.reason!=WaterOceanReason::None) { result.reason=wet.reason==WaterOceanReason::WorldCoordinateFailure ? WaterGeometryReason::WorldCoordinateFailure : WaterGeometryReason::InvalidSurfaceState;result.oceanReason=wet.reason;result.worldError=wet.worldError;return result; }if(!wet.wet) return result;
			waterline=data.ocean->seaLevel;
		}
		const auto depth=SampleWaterShoreDepth(data.shoreDepth.get(),point.position,data.uniformBottomDepthMetres);
		if(depth.reason!=WaterDepthReason::None) { result.reason=depth.reason==WaterDepthReason::WorldCoordinateFailure ? WaterGeometryReason::WorldCoordinateFailure : WaterGeometryReason::InvalidSurfaceState;result.depthReason=depth.reason;result.worldError=depth.worldError;return result; }
		// An authored zero depth is a real dry/breaking boundary, not a clamped
		// positive column. Missing coverage alone uses the explicit uniform value.
		if(depth.depthMetres==0) return result;
		const auto bottom=Scene::ApplyWorldDelta(waterline,{{},{0,-depth.depthMetres,0}});
		if(!bottom.Succeeded()) { result.reason=WaterGeometryReason::WorldCoordinateFailure;result.worldError=bottom.error;return result; }
		if(CompareY(point.position,bottom.position)<0) return result;
		sample.surfacePosition=point.position;sample.surfacePosition.cell.y=waterline.cell.y;sample.surfacePosition.offsetMetres.y=waterline.offsetMetres.y;
		sample.bottomDepthMetres=depth.depthMetres;sample.depthSource=depth.source;sample.depthDiagnostic=depth.diagnostic;sample.depthResource=depth.resource;
		if (!ApplyWave(sample, data.waveField.get(), point.position, depth.gradient, evaluatedWave?&wave:nullptr))
		{
			result.reason = WaterGeometryReason::InvalidSurfaceState;
			return result;
		}
		if (domain == WaterSampleDomain::Volume && CompareY(point.position, sample.surfacePosition) > 0)
			return result;
		if(evaluatedWave)*evaluatedWave=wave;
		result.sample=sample;return result;
	}
}
