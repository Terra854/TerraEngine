// Pure retained upload preparation. This translation unit performs no Vulkan calls.
#include "VulkanWaterPass.h"
#include "VulkanWaterSpillPipeline.h"
#include "Water/WaterDisturbance.h"
#include "Water/WaterDisturbanceMeshTopology.h"
#include "Water/WaterWaveEffectsPublication.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Renderer/Frame/WaterOceanViewPreparation.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>
namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		using namespace WaterDraft;
		void Require(bool value,const char* reason) {if(!value) throw std::runtime_error(reason);}
		template<class T> bool Finite(const T& values) {for(auto value:values) if(!std::isfinite(value)) return false;return true;}
		Float4 Position(glm::dvec3 p,bool valid) {return {float(p.x),float(p.y),float(p.z),valid ? 1.0f : 0.0f};}
		bool Compatible(const Water::WaterPreparedBody& a,const Water::WaterPreparedBody& b)
		{
			if(a.identity!=b.identity || !a.componentGeneration || a.componentGeneration!=b.componentGeneration || !b.enabled || !a.boundary || !b.boundary
				|| a.resources.size()!=b.resources.size() || a.boundary->triangles.size()!=b.boundary->triangles.size()) return false;
			for(std::size_t i=0;i<a.resources.size();++i)
				if(a.resources[i].assetId!=b.resources[i].assetId || a.resources[i].generation!=b.resources[i].generation) return false;
			// The authored wet footprint must retain compatible topology. A
			// changed topology/rotation is conservatively invalid, never guessed.
			const auto river = a.outdoor ? a.outdoor->river : nullptr;
			const auto previousRiver = b.outdoor ? b.outdoor->river : nullptr;
			if (river != previousRiver) return false;
			return a.boundary->triangles==b.boundary->triangles;
		}
		Water::WaveSample EvaluateAmbient(
			const Water::WaterPreparedOutdoorBody& body, const Scene::WorldPosition& point,
			const Water::WaterTime& time, double depth, glm::dvec2 depthGradient)
		{
			if (!body.waveField || !body.waveField->HasDisplacement())
				return {};
			if (body.shoreDepth)
			{
				const auto sampled = Water::SampleWaterShoreDepth(body.shoreDepth.get(), point, body.uniformBottomDepthMetres);
				Require(sampled.reason == Water::WaterDepthReason::None,
					"Water native wave vertex cannot sample the same retained shore depth.");
				depth = sampled.depthMetres;
				depthGradient = sampled.gradient;
			}
			const auto sample = Water::SampleWaterWaveField(*body.waveField, point, time, depth, depthGradient);
			Require(sample.Succeeded(), "Water native wave vertex cannot sample the exact retained wave field.");
			return *sample.value;
		}

		void AppendOceanUpload(WaterSurfaceUpload& output, const WaterUploadRequest& input, const WaterViewPatch& patch,
			const std::shared_ptr<const Water::WaterPreparedBody>& body, const UInt4& identity, bool waterPrevious, bool cameraPrevious)
		{
			const auto& ocean = patch.oceanView;
			Require(ocean && ocean->state == input.publication.current && ocean->body == body && ocean->bodyIndex == patch.bodyIndex
				&& ocean->reference.frameId == input.token.frameId && ocean->reference.viewId == input.token.viewId
				&& ocean->reference.canonicalOrigin == input.currentReference && ocean->localGeometryOrigin == patch.localWaterlineOrigin,
				"Water Ocean geometry is not from this sealed camera and body.");
			Require(ocean->triangles.size() <= input.maximumTriangles - output.triangles.size()
				&& ocean->vertices.size() <= std::numeric_limits<std::uint32_t>::max() - output.vertices.size(),
				"Water Ocean mesh exceeds the declared camera budget.");
			std::optional<OceanVertexHistory> history;
			if (waterPrevious)
			{
				for (const auto& prior : input.previousRenderedRows)
					if (prior.body == body && prior.oceanGeometry && prior.oceanGeometry->state == input.previousRenderedWater)
					{
						history = PrepareOceanVertexHistory(ocean, prior.oceanGeometry, input.previousAcceptedNativeFrameId, input.previousReference);
						break;
					}
			}
			const auto& appearance = input.appearance[output.bodies.size()];
			WaterBodyGpu gpu{};
			gpu.currentOriginLocal = Position(glm::dvec3(ocean->localGeometryOrigin), true);
			if (history)
				gpu.previousOriginLocal = Position(glm::dvec3(history->previous->localGeometryOrigin), true);
			const auto cameraOnly = Scene::LocalizeWorldPosition(ocean->geometryOrigin, input.previousReference,
				Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			gpu.currentOriginInPreviousReference = Position(cameraOnly.offsetMetres, cameraPrevious && cameraOnly.Succeeded());
			gpu.scatterAndOpacity = appearance.scatterAndOpacity;
			gpu.absorptionAndIor = appearance.absorptionAndIor;
			gpu.nativeIdentity = identity;
			const auto compact = static_cast<std::uint32_t>(output.bodies.size());
			output.bodies.push_back(gpu);
			output.preparedBodyRows.push_back(body);
			output.renderedRows.push_back({body, {}, {}, false, ocean});

			const auto baseVertex = static_cast<std::uint32_t>(output.vertices.size());
			output.vertices.reserve(output.vertices.size() + ocean->vertices.size());
			output.triangles.reserve(output.triangles.size() + ocean->triangles.size());
			const auto packed = ReadOceanDisplacedWaveVertices(*ocean);
			const auto previousPacked = history ? ReadOceanDisplacedWaveVertices(*history->previous)
				: std::span<const WaterVertexGpu>{};
			const auto factors = packed.empty() && ocean->waveBasis
				? Water::PrepareWaterWaveTimeFactors(*ocean->waveBasis, ocean->state->time) : std::nullopt;
			const auto previousFactors = previousPacked.empty() && history && history->previous->waveBasis
				? Water::PrepareWaterWaveTimeFactors(*history->previous->waveBasis, history->previous->state->time) : std::nullopt;
			const auto depth = body->outdoor->uniformBottomDepthMetres;
			// Without temporal history the worker-packed array is already the
			// exact native payload. History still belongs to this accepted view.
			if (!packed.empty() && !history)
				output.vertices.insert(output.vertices.end(), packed.begin(), packed.end());
			else for (std::size_t index = 0; index < ocean->vertices.size(); ++index)
			{
				auto vertex = history ? ReadOceanHistoryVertex(*history, static_cast<std::uint32_t>(index)) : ocean->vertices[index];
				if (!packed.empty())
				{
					vertex.currentPosition = packed[index].currentPosition;
					vertex.currentSurface = packed[index].currentSurface;
				}
				else
				{
					const auto sample = factors ? Water::ReadWaterWaveSpatialBasis(*ocean->waveBasis, *factors, index)
						: EvaluateAmbient(*body->outdoor, ocean->canonicalVertices[index], ocean->state->time, depth, {});
					ApplyOceanWaveSample(vertex, sample);
				}
				if (history && vertex.previousPosition[3] > 0.0f)
				{
					if (!previousPacked.empty())
						vertex.previousPosition = previousPacked[index].currentPosition;
					else
					{
						const auto old = previousFactors
							? Water::ReadWaterWaveSpatialBasis(*history->previous->waveBasis, *previousFactors, index)
							: EvaluateAmbient(*body->outdoor, history->previous->canonicalVertices[index],
								history->previous->state->time, depth, {});
						vertex.previousPosition[1] += static_cast<float>(old.heightMetres);
					}
				}
				Require(Finite(vertex.currentPosition) && Finite(vertex.previousPosition) && Finite(vertex.currentSurface),
					"Water Ocean native vertex is nonfinite.");
				output.vertices.push_back(vertex);
			}
			for (auto triangle : ocean->triangles)
			{
				Require(triangle.indicesAndBody[3] == std::numeric_limits<std::uint32_t>::max(),
					"Water Ocean mesh unexpectedly owned a compact row before admission.");
				for (std::size_t corner = 0; corner < 3u; ++corner)
				{
					Require(triangle.indicesAndBody[corner] < ocean->vertices.size(), "Water Ocean triangle has an invalid vertex.");
					triangle.indicesAndBody[corner] += baseVertex;
				}
				triangle.indicesAndBody[3] = compact;
				output.triangles.push_back(triangle);
			}
		}

		// Pack the optional field into an unused part of the existing vertex
		// payload. Its lifetime is already protected by the Water frame's
		// native upload ledger. The base surface and depth stay identical.
		void ApplyWaterFoam(WaterSurfaceUpload& upload, std::size_t start,
			const std::shared_ptr<const Water::WaterPreparedBody>& body, std::size_t bodyCapacity)
		{
			const auto& effects = upload.publication.effects;
			if (!effects || !Water::MatchesWaveEffectsPublication(*effects, upload.publication))
				return;
			const auto row = std::find_if(effects->bodies.begin(), effects->bodies.end(),
				[&](const auto& item) { return item.body == body && item.foamEnabled && item.foam
					&& item.gate == Water::WaveEffectsBodyGate::Prepared; });
			if (row == effects->bodies.end() || row->foam->publication != upload.publication.current || !row->foam->current)
				return;
			const auto& field = *row->foam->current;
			if (row->domain && row->domain->sourceLocal && body->boundary && field.domain)
			{
				// A two-triangle finite body can contain many independent foam
				// cells. Retain their exact optical values for fragment lookup.
				const auto& grid = *field.domain;
				const auto& mask = row->domain->mask;
				const auto local = Scene::LocalizeWorldPosition(grid.origin, body->boundary->waterlineOrigin, 1000000.0);
				const auto cells = std::size_t(grid.width) * grid.height;
				Require(mask && grid.body == body->identity && grid.revision == mask->revision && grid.origin == mask->origin
					&& grid.width == mask->width && grid.height == mask->height && grid.spacingMetres == mask->spacingMetres
					&& local.Succeeded() && cells && cells <= Water::kMaximumFoamCells
					&& cells == field.crest.size() && cells == field.interaction.size() && cells == grid.wet.size()
					&& (grid.presentationAttenuation.empty() || cells == grid.presentationAttenuation.size())
					&& std::isfinite(grid.spacingMetres) && grid.spacingMetres > 0, "Water local foam grid is malformed.");
				auto& words = upload.foamGridWords;
				if (words.empty())
					words.resize(bodyCapacity);
				Require(words.size() <= std::numeric_limits<std::uint32_t>::max() / 4u - 5u - cells,
					"Water local foam grid exceeds native byte addressing.");
				words[upload.bodies.size() - 1] = static_cast<std::uint32_t>(words.size() * 4);
				words.insert(words.end(), {std::bit_cast<std::uint32_t>(float(local.offsetMetres.x)),
					std::bit_cast<std::uint32_t>(float(local.offsetMetres.z)),
					std::bit_cast<std::uint32_t>(float(grid.spacingMetres)), grid.width, grid.height});
				for (std::size_t i = 0; i < cells; ++i)
				{
					const double weight = grid.presentationAttenuation.empty() ? 1.0 : grid.presentationAttenuation[i];
					const double coverage = grid.wet[i] ? (1 - (1 - field.crest[i]) * (1 - field.interaction[i])) * weight : 0;
					words.push_back(std::bit_cast<std::uint32_t>(float(coverage)));
				}
				for (std::size_t i = start; i < upload.vertices.size(); ++i)
					upload.vertices[i].currentSurface[3] = 3.0f;
				return;
			}
			const auto& origin = upload.bodies.back().currentOriginLocal;
			// Sparse ambient crest probes are simulation input. Render coherent
			// transported foam and retain visible spill geometry and interaction foam.
			const Water::WaterFoamCoverageLookup coverage(field, upload.currentReference);
			for (std::size_t index = start; index < upload.vertices.size(); ++index)
			{
				auto& vertex = upload.vertices[index];
				// Use the same local float addition as the original mesh draw
				// before mapping the actual native corner into the logical grid.
				const glm::vec3 position{vertex.currentPosition[0] + origin[0],
					vertex.currentPosition[1] + origin[1], vertex.currentPosition[2] + origin[2]};
				const auto sample = coverage.SampleForSurface(position);
				if (sample.reason == Water::FoamReason::None && sample.wet)
					vertex.currentSurface[3] = 1.0f + static_cast<float>(sample.coverage);
			}
		}

		const Water::WaterBodyDisturbanceState* CurrentDisturbance(const Water::WaterSurfaceState& state,const Water::WaterPreparedBody& body)
		{
			const auto found=std::lower_bound(state.disturbances.begin(),state.disturbances.end(),body.identity.objectId,[](const auto& row,const UUID& id){return row.identity.objectId<id;});
			if(found==state.disturbances.end()||found->identity.objectId!=body.identity.objectId)return nullptr;
			Require(found->identity==body.identity&&found->componentGeneration==body.componentGeneration&&found->transformRevision==body.transformRevision,"Water disturbance attachment/transform is stale.");
			if(found->frame)Require(found->frame->grid&&found->frame->grid->identity==body.identity&&found->frame->grid->boundary==body.boundary
				&&found->frame->time.epoch==state.time.epoch&&found->frame->time.tick==state.time.tick&&found->frame->time.seconds==state.time.seconds,"Water disturbance frame is not from this exact publication time/body.");
			return &*found;
		}
		glm::dvec3 MeshBaseLocal(const Water::WaterRippleMesh& mesh,std::size_t vertex)
		{
			Require(mesh.grid&&mesh.grid->boundary&&vertex<mesh.vertices.size(),"Water clipped mesh has no retained canonical grid owner.");
			const auto local=Scene::LocalizeWorldPosition(mesh.vertices[vertex].basePosition,mesh.grid->boundary->waterlineOrigin,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			Require(local.Succeeded()&&local.offsetMetres.y==0,"Water clipped base vertex is not on its actual canonical waterline.");return local.offsetMetres;
		}
		bool SameMeshTopology(const Water::WaterRippleMesh& current,const Water::WaterRippleMesh& previous)
		{
			if(&current==&previous)return true;
			if(current.triangles!=previous.triangles||current.vertices.size()!=previous.vertices.size())return false;
			for(std::size_t i=0;i<current.vertices.size();++i)if(MeshBaseLocal(current,i)!=MeshBaseLocal(previous,i))return false;
			return true;
		}
		Water::WaterRippleSample Evaluate(const Water::WaterRippleFrame& frame,const Water::WaterRippleMeshVertex& vertex)
		{
			const auto result=Water::SampleWaterRippleStencil(frame,vertex.stencil);
			Require(result.reason==Water::WaterRippleReason::None&&result.sample.wet,"Water clipped vertex stencil cannot resolve its exact wet field.");return result.sample;
		}

	}
	std::shared_ptr<const WaterSurfaceUpload> PrepareWaterSurfaceUpload(const WaterUploadRequest& input,std::string& reason)
	{
		try {
			const auto& state=input.publication.current;
			Require(input.identityMode==WaterIdentityMode::ColorOnlyUnselectable || input.identityMode==WaterIdentityMode::RequireTypedWater,"Water selection mode is unknown.");
			Require(state && state->sceneGeneration && state->publicationRevision && state->time.epoch,"Water publication is not commissioned.");
			Require(input.token.frameId && input.token.rendererGeneration && input.token.backendGeneration && input.token.viewId && input.token.targetGeneration
				&& input.token.publicationRevision==state->publicationRevision && input.token.waterEpoch==state->time.epoch && input.token.waterTick==state->time.tick,"Water frame token does not match its sealed publication.");
			Require(input.patches.size()==input.appearance.size() && (input.identityMode==WaterIdentityMode::ColorOnlyUnselectable
				? input.nativeIdentities.empty() : input.patches.size()==input.nativeIdentities.size()),"Water patch identity/appearance rows differ from their explicit selection mode.");
			Require(Finite(input.view.currentRasterViewProjection) && Finite(input.view.previousRasterViewProjection)
				&& Finite(input.view.inverseCurrentRasterViewProjection) && Finite(input.view.jitterUV),"Water camera matrices are nonfinite.");
			for(const auto extent:input.view.extents) Require(extent!=0,"Water view has no exact raster/output extent.");
			const auto nativeFrame=std::uint64_t(input.view.recordingTokens[0])|(std::uint64_t(input.view.recordingTokens[1])<<32u);
			const auto previousFrame=std::uint64_t(input.view.recordingTokens[2])|(std::uint64_t(input.view.recordingTokens[3])<<32u);
			Require(nativeFrame==input.token.frameId,"Water raster camera does not belong to this native frame.");
			const bool cameraPrevious=(input.view.state[0]&1u) && previousFrame && previousFrame==input.previousAcceptedNativeFrameId;
			const bool waterPrevious=cameraPrevious && input.previousRenderedWater && input.previousRenderedWater->sceneGeneration==state->sceneGeneration
				&& input.previousRenderedWater->time.epoch==state->time.epoch && input.previousRenderedWater->time.tick<=state->time.tick;
			for(std::size_t i=1;i<state->disturbances.size();++i)Require(state->disturbances[i-1].identity.objectId<state->disturbances[i].identity.objectId,"Water disturbance rows are not uniquely ordered.");
			auto output=std::make_shared<WaterSurfaceUpload>();output->publication=input.publication;output->previousRenderedWater=input.previousRenderedWater;
			output->currentReference=input.currentReference;output->view=input.view;output->token=input.token;output->identityMode=input.identityMode;
			for(std::size_t row=0;row<input.patches.size();++row) {
				const auto& patch=input.patches[row];Require(patch.bodyIndex<state->bodies.size(),"Water patch body index is stale.");
				const auto& body=state->bodies[patch.bodyIndex];Require(body && body->enabled && body->identity.sceneGeneration==state->sceneGeneration,"Water patch has no current body owner.");
				WaterDraft::UInt4 identity{};
				if(input.identityMode==WaterIdentityMode::RequireTypedWater) {
					identity=input.nativeIdentities[row];Require((identity[1]&0x80000000u) && (identity[1]&0x7fffffffu)
						&& identity[3]==0x57415452u,"Water requires its tagged typed native visibility record, not a mesh placeholder.");
				}
				const auto& appearance=input.appearance[row];Require(Finite(appearance.scatterAndOpacity) && Finite(appearance.absorptionAndIor)
					&& appearance.scatterAndOpacity[3]>=0 && appearance.scatterAndOpacity[3]<=1 && appearance.absorptionAndIor[3]>=1,"Water appearance is invalid.");
				if (patch.oceanView)
				{
					const auto start = output->vertices.size();
					AppendOceanUpload(*output, input, patch, body, identity, waterPrevious, cameraPrevious);
					ApplyWaterFoam(*output, start, body, input.patches.size());
					continue;
				}
				Require(bool(body->boundary), "Finite Water patch has no retained boundary.");
				const auto current=Scene::LocalizeWorldPosition(body->boundary->waterlineOrigin,input.currentReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				Require(current.Succeeded() && glm::vec3(current.offsetMetres)==patch.localWaterlineOrigin,"Water patch origin differs from its exact canonical reference.");
				const WaterRenderedSurfaceRow* priorRow=nullptr;
				if(waterPrevious)for(const auto& row:input.previousRenderedRows)if(row.body&&Compatible(*body,*row.body)){
					Require(std::find(input.previousRenderedWater->bodies.begin(),input.previousRenderedWater->bodies.end(),row.body)!=input.previousRenderedWater->bodies.end(),"Water previous row is not from the accepted publication.");priorRow=&row;break;}
				const auto* disturbance=CurrentDisturbance(*state,*body);
				const bool active=disturbance&&disturbance->applySurfaceDisplacement&&disturbance->frame&&!disturbance->frame->tiles.empty();
				if(active)Require(Water::MatchesWaterPoolPreparedMesh(*disturbance),"Water active displacement has no commissioned clipped mesh.");
				if(priorRow&&priorRow->displaced)Require(priorRow->frame&&priorRow->mesh&&priorRow->frame->grid==priorRow->mesh->grid
					&&priorRow->frame->grid->boundary==priorRow->body->boundary&&priorRow->frame->time.epoch==input.previousRenderedWater->time.epoch
					&&priorRow->frame->time.tick==input.previousRenderedWater->time.tick&&priorRow->frame->time.seconds==input.previousRenderedWater->time.seconds,"Water prior displaced row is not the accepted native field.");
				// Keep the exact prior refined topology for the final displaced->flat
				// transition. The next accepted flat frame can use boundary triangles.
				const auto mesh=active?disturbance->mesh:(priorRow&&priorRow->displaced?priorRow->mesh:nullptr);
				if(mesh)Require(mesh->grid&&mesh->vertices.size()<=Water::kMaximumWaterRippleMeshVertices&&mesh->triangles.size()<=Water::kMaximumWaterRippleMeshTriangles,"Water clipped mesh exceeds its commissioned budget.");
				bool priorValid=priorRow!=nullptr;
				if (priorValid && priorRow->displaced)
				{
					// When adaptive topology changed, reuse motion only if this mesh
					// explicitly included the actual previously drawn field's support.
					const auto adaptive = active ? disturbance->adaptiveMesh.get() : nullptr;
					priorValid = mesh && ((adaptive && (adaptive->previous == priorRow->frame || adaptive->current == priorRow->frame))
						|| SameMeshTopology(*mesh, *priorRow->mesh));
				}
				const auto previous=priorValid?Scene::LocalizeWorldPosition(priorRow->body->boundary->waterlineOrigin,input.previousReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres):Scene::WorldLocalizationResult{};
				priorValid=priorValid&&previous.Succeeded();
				const auto currentInPrevious=Scene::LocalizeWorldPosition(body->boundary->waterlineOrigin,input.previousReference,Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				WaterBodyGpu gpu{};gpu.currentOriginLocal=Position(current.offsetMetres,true);gpu.previousOriginLocal=Position(previous.offsetMetres,priorValid);
				gpu.currentOriginInPreviousReference=Position(currentInPrevious.offsetMetres,cameraPrevious&&currentInPrevious.Succeeded());
				gpu.scatterAndOpacity=appearance.scatterAndOpacity;gpu.absorptionAndIor=appearance.absorptionAndIor;gpu.nativeIdentity=identity;
				Require(output->bodies.size()<std::numeric_limits<std::uint32_t>::max(),"Water body rows exceed uint32.");const auto bodyRow=static_cast<std::uint32_t>(output->bodies.size());output->bodies.push_back(gpu);output->preparedBodyRows.push_back(body);
				output->renderedRows.push_back({body,mesh,active?disturbance->frame:nullptr,active});
				const auto appendVertex=[&](glm::dvec3 base,std::size_t meshIndex){Water::WaterRippleSample now{},before{};
					if(active)now=Evaluate(*disturbance->frame,mesh->vertices[meshIndex]);
					if(priorValid&&priorRow->displaced)before=Evaluate(*priorRow->frame,mesh->vertices[meshIndex]);
					WaterVertexGpu vertex{};vertex.currentPosition=Position(base+glm::dvec3(0,now.displacementMetres,0),true);
					vertex.previousPosition=Position(base+glm::dvec3(0,before.displacementMetres,0),priorValid);
					vertex.currentSurface={float(now.gradient.x),float(now.gradient.y),float(now.verticalVelocityMetresPerSecond),1};
					Require(Finite(vertex.currentPosition)&&Finite(vertex.previousPosition)&&Finite(vertex.currentSurface),"Water displayed vertex/gradient cannot be represented locally.");
					Require(output->vertices.size()<std::numeric_limits<std::uint32_t>::max(),"Water vertex addressing exceeds uint32.");output->vertices.push_back(vertex);
				};
				const auto foamVertexStart = output->vertices.size();
				if (body->outdoor && body->outdoor->waveMesh)
				{
					const auto& surface = *body->outdoor->waveMesh;
					Require(surface.anchor == body->boundary->waterlineOrigin && !mesh
						&& surface.triangles.size() <= input.maximumTriangles - output->triangles.size()
						&& surface.vertices.size() <= std::numeric_limits<std::uint32_t>::max() - output->vertices.size(),
						"Water refined wave mesh does not match the finite body or exceeds its declared budget.");
					const auto base = static_cast<std::uint32_t>(output->vertices.size());
					const bool wavePrior = priorValid && priorRow && priorRow->body->outdoor == body->outdoor;
					for (const auto& corner : surface.vertices)
					{
						const auto world = Scene::ApplyWorldDelta(surface.anchor, {{}, corner.positionMetres});
						Require(world.Succeeded(), "Water refined wave vertex cannot be represented canonically.");
						const auto sample = EvaluateAmbient(*body->outdoor, world.position, state->time,
							corner.authoredDepthMetres, corner.authoredDepthGradient);
						WaterVertexGpu vertex{};
						vertex.currentPosition = Position(corner.positionMetres + glm::dvec3(0.0, sample.heightMetres, 0.0), true);
						vertex.previousPosition = Position(corner.positionMetres, false);
						if (wavePrior)
						{
							const auto old = EvaluateAmbient(*body->outdoor, world.position, input.previousRenderedWater->time,
								corner.authoredDepthMetres, corner.authoredDepthGradient);
							vertex.previousPosition = Position(corner.positionMetres + glm::dvec3(0.0, old.heightMetres, 0.0), true);
						}
						const auto slope = corner.baseGradient + sample.heightGradient;
						vertex.currentSurface = {static_cast<float>(slope.x), static_cast<float>(slope.y),
							static_cast<float>(sample.verticalVelocityMetresPerSecond), 1.0f};
						Require(Finite(vertex.currentPosition) && Finite(vertex.previousPosition) && Finite(vertex.currentSurface),
							"Water wave geometry exceeds the native float representation.");
						output->vertices.push_back(vertex);
					}
					for (const auto& triangle : surface.triangles)
					{
						Require(triangle[0] < surface.vertices.size() && triangle[1] < surface.vertices.size()
							&& triangle[2] < surface.vertices.size(), "Water refined wave mesh has a stale index.");
						output->triangles.push_back({{base + triangle[0], base + triangle[1], base + triangle[2], bodyRow}});
					}
				}
				else if (body->outdoor && body->outdoor->river)
				{
					// Duplicate shared bank vertices at a triangle boundary so each
					// fragment uses the exact geometric slope returned by gameplay.
					const auto& river = *body->outdoor->river;
					Require(river.anchor == body->boundary->waterlineOrigin && !mesh,
						"Water River upload must retain its exact 3D authored anchor.");
					for (const auto& triangle : river.triangles)
					{
						Require(output->triangles.size() < input.maximumTriangles
							&& output->vertices.size() <= std::numeric_limits<std::uint32_t>::max() - 3u
							&& triangle.normal.y > 0.0, "Water River topology exceeds its budget or has no upward slope.");
						WaterTriangleGpu indices{};
						indices.indicesAndBody[3] = bodyRow;
						for (std::size_t corner = 0; corner < 3u; ++corner)
						{
							const auto index = triangle.vertices[corner];
							Require(index < river.vertices.size(), "Water River has a stale bank vertex.");
							indices.indicesAndBody[corner] = static_cast<std::uint32_t>(output->vertices.size());
							appendVertex(river.vertices[index].positionMetres, 0);
							auto& surface = output->vertices.back().currentSurface;
							surface[0] = static_cast<float>(-triangle.normal.x / triangle.normal.y);
							surface[1] = static_cast<float>(-triangle.normal.z / triangle.normal.y);
							Require(Finite(surface), "Water River native slopes are not representable.");
						}
						output->triangles.push_back(indices);
					}
				}
				else if(mesh){
					Require(mesh->triangles.size()<=input.maximumTriangles-output->triangles.size()&&mesh->vertices.size()<=std::numeric_limits<std::uint32_t>::max()-output->vertices.size(),"Water refined upload exceeds its declared frame budget.");
					const auto first=std::uint32_t(output->vertices.size());for(std::size_t i=0;i<mesh->vertices.size();++i)appendVertex(MeshBaseLocal(*mesh,i),i);
					for(const auto& triangle:mesh->triangles){WaterTriangleGpu indices{};indices.indicesAndBody[3]=bodyRow;for(std::size_t corner=0;corner<3;++corner){Require(triangle[corner]<mesh->vertices.size(),"Water clipped triangle has a stale vertex index.");indices.indicesAndBody[corner]=first+triangle[corner];}output->triangles.push_back(indices);}
				}else for(const auto& triangle:body->boundary->triangles){
					Require(output->triangles.size()<input.maximumTriangles&&output->vertices.size()<=std::numeric_limits<std::uint32_t>::max()-3u,"Water triangle upload exceeds its declared budget.");WaterTriangleGpu indices{};indices.indicesAndBody[3]=bodyRow;
					for(std::size_t corner=0;corner<3;++corner){Require(std::isfinite(triangle[corner].x)&&std::isfinite(triangle[corner].y),"Water retained triangle is nonfinite.");indices.indicesAndBody[corner]=std::uint32_t(output->vertices.size());appendVertex({triangle[corner].x,0,triangle[corner].y},0);}output->triangles.push_back(indices);
				}

				ApplyWaterFoam(*output, foamVertexStart, body, input.patches.size());
			}
			if(input.spillView){std::string spillReason;const auto candidate=AppendWaterSpillUpload(output,input,*input.spillView,spillReason);if(candidate){reason.clear();return candidate;}reason="Optional spill unavailable: "+spillReason;return output;}
			// Optional preparation failure preserves every usable primary surface.
			reason.clear();return output;
		} catch(const std::exception& error) {reason=error.what();return {};}
	}

	bool PairWaterPreviousAccepted(const WaterSurfaceUpload& prior,std::uint64_t expected,WaterUploadRequest& next) noexcept
	{
		const auto& a=prior.token; const auto& b=next.token;
		if(!expected || a.frameId!=expected || expected>=b.frameId || !prior.publication.current || !next.publication.current
			|| a.rendererGeneration!=b.rendererGeneration || a.backendGeneration!=b.backendGeneration
			|| a.viewId!=b.viewId || a.targetGeneration!=b.targetGeneration || a.waterEpoch!=b.waterEpoch
			|| prior.publication.current->sceneGeneration!=next.publication.current->sceneGeneration
			|| a.publicationRevision!=prior.publication.current->publicationRevision || a.publicationRevision>b.publicationRevision
			|| a.waterTick>b.waterTick || prior.currentReference!=next.previousReference) return false;
		// Copy only small actual row owners. Allocation failure preserves the
		// previous request atomically; large geometry buffers are never copied.
		if(prior.renderedRows.size()!=prior.bodies.size()||prior.preparedBodyRows.size()!=prior.bodies.size())return false;
		try {auto rows=prior.renderedRows;next.previousRenderedRows=std::move(rows);next.previousRenderedWater=prior.publication.current;next.previousAcceptedNativeFrameId=expected;return true;}catch(...){return false;}
	}

}
