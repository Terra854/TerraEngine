#include "VulkanWaterHistory.h"
#include "VulkanWaterHistoryAnchor.h"
#include "WaterContactRenderPreparation.h"
#include "Renderer/Graph/RenderFramePublication.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		void Need(bool b, const char *why)
		{
			if (!b)
				throw std::runtime_error(why);
		}
		template <class A> bool Finite(const A &data)
		{
			for (auto v : data)
				if (!std::isfinite(v))
					return false;
			return true;
		}
		const RenderViewPresentationInput &Presentation(const PostProcessHistoryState &history)
		{
			Need(history.frameId && history.recordingId && history.publication &&
					 history.publication->frameId == history.frameId &&
					 history.presentationIndex < history.publication->presentationInputs.size(),
				 "Water history has no exact sealed native view.");
			Need(history.scope.lifecycle.rendererSessionGeneration == history.publication->rendererSessionGeneration &&
					 history.scope.lifecycle.backendResourceGeneration ==
						 history.publication->backendResourceGeneration,
				 "Water history lifecycle differs from its native publication.");
			const auto &presentation=history.publication->presentationInputs[history.presentationIndex];
			Need(presentation.referenceFrame.IsValid()&&presentation.referenceFrame.frameId==history.frameId,"Water history reference frame is incomplete or belongs to another frame.");
			return presentation;
		}
		void QualifySource(const WaterSurfaceUpload &source, const PostProcessHistoryState &history,
						   std::uint64_t target)
		{
			const auto &presentation = Presentation(history);
			const auto &token = source.token;
			Need(token.frameId == history.frameId &&
					 token.rendererGeneration == history.scope.lifecycle.rendererSessionGeneration &&
					 token.backendGeneration == history.scope.lifecycle.backendResourceGeneration &&
					 token.viewId == presentation.referenceFrame.viewId && token.targetGeneration == target &&
					 source.currentReference == presentation.referenceFrame.canonicalOrigin,
				 "Water coverage source is not the exact native history view/target.");
			Need(source.publication.current &&
					 source.publication.current == history.publication->waterPublication.current &&
					 source.publication.current->sceneGeneration == history.publication->sceneGeneration &&
					 token.publicationRevision == source.publication.current->publicationRevision &&
					 token.waterEpoch == source.publication.current->time.epoch &&
					 token.waterTick == source.publication.current->time.tick &&
					 source.bodies.size() == source.preparedBodyRows.size() &&
					 source.bodies.size() == source.renderedRows.size(),
				 "Water coverage source rows/publication are incomplete.");
			Need(presentation.waterPatches.size()==source.bodies.size(),"Water coverage rows do not match the sealed view patches.");
			for (std::size_t i = 0; i < source.bodies.size(); ++i)
			{
				const auto&patch=presentation.waterPatches[i];
				Need(patch.bodyIndex<source.publication.current->bodies.size()
					&&source.publication.current->bodies[patch.bodyIndex]==source.preparedBodyRows[i]
					&&patch.oceanView==source.renderedRows[i].oceanGeometry
					&&patch.localWaterlineOrigin==glm::vec3(source.bodies[i].currentOriginLocal[0],source.bodies[i].currentOriginLocal[1],source.bodies[i].currentOriginLocal[2]),
					"Water coverage geometry is not the exact sealed per-view owner.");
				Need(ReadWaterHistoryRenderedAnchor(source,i,&presentation.referenceFrame).has_value(),
					 "Water coverage row has no exact retained rendered anchor/field/reference.");
			}
		}
		const WaterRenderedSurfaceRow *Matching(const WaterSurfaceUpload *source, const Water::WaterPreparedBody &body)
		{
			if (source)
				for (const auto &row : source->renderedRows)
					if (row.body && row.body->identity.objectId == body.identity.objectId &&
						row.body->identity.sceneGeneration == body.identity.sceneGeneration &&
						row.body->identity.objectGeneration == body.identity.objectGeneration &&
						row.body->componentGeneration == body.componentGeneration)
						return &row;
			return nullptr;
		}
		void AddEffectDraw(WaterHistoryPlan &plan, const PostProcessHistoryState &sourceHistory,
			const RenderViewPresentationInput &currentView, std::shared_ptr<const WaterEffectFrame> source,
			bool contact, bool previous)
		{
			if (!source)
				return;
			const auto streamUpload = ReadWaterEffectFrameUpload(*source);
			const auto contactUpload = ReadWaterContactFrameUpload(*source);
			const auto &publication = *sourceHistory.publication;
			Need(contact ? (contactUpload && contactUpload->observations &&
					contactUpload->observations == publication.waterContactVisual &&
					contactUpload->observations->water == publication.waterPublication.current)
				: (streamUpload && streamUpload->sources && streamUpload->sources == publication.waterPublication.sources &&
					streamUpload->sources->water == publication.waterPublication.current),
				"Water effect coverage has no exact retained color publication.");
			const auto &token = contact ? contactUpload->token : streamUpload->token;
			const auto &reference = contact ? contactUpload->reference : streamUpload->reference;
			const auto &view = contact ? contactUpload->view : streamUpload->view;
			const auto &segments = contact ? contactUpload->segments : streamUpload->segments;
			const auto &id = plan.identity;
			const auto &oldView = Presentation(sourceHistory);
			const auto &water = *publication.waterPublication.current;
			Need(token.frameId == sourceHistory.frameId && token.rendererGeneration == publication.rendererSessionGeneration &&
				token.backendGeneration == publication.backendResourceGeneration && token.viewId == id.nativeViewId &&
				token.targetGeneration == id.nativeTargetGeneration && reference == oldView.referenceFrame.canonicalOrigin &&
				token.publicationRevision == water.publicationRevision && token.waterEpoch == water.time.epoch &&
				token.waterTick == water.time.tick && view.extentAndCount == WaterDraft::UInt4{id.currentView.extents[0],
					id.currentView.extents[1], std::uint32_t(segments.size()), 0} && !segments.empty(),
				"Water effect coverage differs from its accepted native view, time or target.");
			Need(previous || (view.currentRasterViewProjection == id.currentView.currentRasterViewProjection &&
				reference == id.currentReference), "Water current effect coverage must repeat the color raster.");
			WaterHistoryEffectDraw draw;
			draw.source = std::move(source);
			draw.previous = previous;
			draw.view = view;
			draw.segments = segments;
			draw.view.currentRasterViewProjection = id.currentView.currentRasterViewProjection;
			draw.view.cameraLocal = {currentView.cameraLocalPosition.x, currentView.cameraLocalPosition.y,
				currentView.cameraLocalPosition.z, 1};
			const auto delta = Scene::LocalizeWorldPosition(reference, id.currentReference,
				Scene::kTransformSpaceMaximumRelativeRadiusMetres);
			Need(delta.Succeeded(), "Water previous effect cannot localize to the current view.");
			draw.rows.reserve(draw.segments.size());
			for (auto &segment : draw.segments)
			{
				// Reproject the actual previous capsule in the current camera. The
				// simulation's prior parcel positions can precede that rendered frame.
				if (previous && reference != id.currentReference)
					for (unsigned axis = 0; axis < 3; ++axis)
					{
						segment.headKind[axis] = float(delta.offsetMetres[axis] + segment.headKind[axis]);
						segment.tailRadius[axis] = float(delta.offsetMetres[axis] + segment.tailRadius[axis]);
					}
				Need(Finite(segment.headKind) && Finite(segment.tailRadius), "Water reprojected effect geometry is invalid.");
				const auto kind = contact ? (segment.headKind[3] == float(WaterContactVisualKind::Wake)
					? WaterTransientClass::Wake : WaterTransientClass::Splash) : WaterTransientClass::Pour;
				auto classes = std::uint32_t(kind);
				if (!contact && segment.headKind[3] == 2.0f)
					classes |= std::uint32_t(WaterTransientClass::Splash);
				draw.rows.push_back({id.samples, previous ? 1u : 0u, classes, contact ? 1u : 0u});
			}
			plan.effects.push_back(std::move(draw));
		}
	} // namespace
	std::shared_ptr<const WaterHistoryPlan> PrepareWaterHistoryPlan(const WaterHistoryPlanRequest &in,
																	std::string &reason)
	{
		reason.clear();
		if (!in.temporalEnabled)
			return {};
		try
		{
			Need(in.currentHistory && in.nativeViewId && in.nativeTargetGeneration &&
					 (in.samples == 1 || in.samples == 4),
				 "Water temporal coverage has no concrete native identity/sample tuple.");
			const auto &current = *in.currentHistory;
			const auto &present = Presentation(current);
			const auto &signature = current.signature;
			Need(present.referenceFrame.viewId == in.nativeViewId &&
					 present.referenceFrame.canonicalOrigin == in.currentReference &&
					 in.currentView.extents == WaterDraft::UInt4{signature.internalWidth, signature.internalHeight,
																 signature.outputWidth, signature.outputHeight} &&
					 signature.internalWidth && signature.internalHeight && signature.outputWidth &&
					 signature.outputHeight,
				 "Water temporal coverage extent/reference differs from the native history view.");
			Need(Finite(in.currentView.currentRasterViewProjection) && Finite(in.currentView.jitterUV),
				 "Water temporal coverage current raster projection/jitter is nonfinite.");
			const auto frame = std::uint64_t(in.currentView.recordingTokens[0]) |
							   (std::uint64_t(in.currentView.recordingTokens[1]) << 32u);
			Need(frame == current.frameId, "Water temporal coverage camera does not belong to this recording.");
			const WaterSurfaceUpload *prior = nullptr;
			if (in.previousHistory)
			{
				const auto &old = *in.previousHistory;
				Presentation(old);
				Need(old.frameId < current.frameId && old.scope == current.scope && old.signature == current.signature,
					 "Water previous coverage crossed a normal view/cut/resize/lifecycle boundary.");
				if (in.acceptedPreviousSurface)
				{
					QualifySource(*in.acceptedPreviousSurface, old, in.nativeTargetGeneration);
					prior = in.acceptedPreviousSurface.get();
				}
			}
			if (in.currentSurface)
			{
				QualifySource(*in.currentSurface, current, in.nativeTargetGeneration);
				Need(in.currentSurface->view.currentRasterViewProjection ==
							 in.currentView.currentRasterViewProjection &&
						 in.currentSurface->view.jitterUV == in.currentView.jitterUV,
					 "Water current coverage differs from actual color raster jitter/projection.");
			}
			const bool drawCurrent = in.currentSurface && !in.currentSurface->triangles.empty();
			const bool drawPrevious = prior && !prior->triangles.empty();
			const bool drawEffects = in.currentEffects.stream || in.currentEffects.contact ||
				(in.previousHistory && (in.acceptedPreviousEffects.stream || in.acceptedPreviousEffects.contact));
			if (!drawCurrent && !drawPrevious && !drawEffects)
				return {};
			auto result = std::make_shared<WaterHistoryPlan>();
			result->identity = in;
			const auto add = [&](std::shared_ptr<const WaterSurfaceUpload> source, bool previous)
			{
				WaterHistoryDrawPlan draw;
				draw.source = source;
				draw.view = in.currentView;
				draw.bodies = source->bodies;
				draw.acceptedPrevious = previous;
				for (std::size_t i = 0; i < source->bodies.size(); ++i)
				{
					const auto &row = source->renderedRows[i];
					const auto &body = *row.body;
					const auto anchor=ReadWaterHistoryRenderedAnchor(*source,i);
					Need(anchor.has_value(),"Water retained source anchor changed after qualification.");
					const auto local = Scene::LocalizeWorldPosition(*anchor, in.currentReference,
																	Scene::kTransformSpaceMaximumRelativeRadiusMetres);
					Need(local.Succeeded(), "Water accepted previous geometry cannot localize into the current "
											"canonical view; reset normal view history before retry.");
					draw.bodies[i].currentOriginLocal = {float(local.offsetMetres.x), float(local.offsetMetres.y),
														 float(local.offsetMetres.z), 1};
					Need(Finite(draw.bodies[i].currentOriginLocal),
						 "Water reprojected body cannot be represented locally.");
					std::uint32_t reasons = 0;
					const auto *other = Matching(previous ? in.currentSurface.get() : prior, body);
					if (!other)
						reasons |= std::uint32_t(WaterHistoryReactiveReason::OwnerDiscontinuity);
					// The current optical surface always transmits opaque input; a zero
					// distortion knob does not make background motion equal surface
					// motion. Until an actual optical-input proof is supplied, reject
					// that history conservatively rather than certify false velocity.
					reasons |= std::uint32_t(WaterHistoryReactiveReason::OpticalInput);
					if (body.appearance.refractionStrength > 0 && body.appearance.surfaceOpacity > 0)
						reasons |= std::uint32_t(WaterHistoryReactiveReason::Refraction);
					if (other)
					{
						if (body.appearance != other->body->appearance)
							reasons |= std::uint32_t(WaterHistoryReactiveReason::Material);
						if (WaterHistoryHasMovingField(row) || WaterHistoryHasMovingField(*other))
							reasons |= std::uint32_t(WaterHistoryReactiveReason::Displacement);
					}
					else if (WaterHistoryHasMovingField(row))
						reasons |= std::uint32_t(WaterHistoryReactiveReason::Displacement);
					if (prior && in.currentSurface && prior->token.waterEpoch != in.currentSurface->token.waterEpoch)
						reasons |= std::uint32_t(WaterHistoryReactiveReason::WaterEpoch);
					draw.rows.push_back(
						{in.samples, previous ? 1u : 0u, std::uint32_t(WaterTransientClass::Surface), reasons});
				}
				result->draws.push_back(std::move(draw));
			};
			if (drawCurrent)
				add(in.currentSurface, false);
			if (drawPrevious)
				add(in.acceptedPreviousSurface, true);
			AddEffectDraw(*result, current, present, in.currentEffects.stream, false, false);
			AddEffectDraw(*result, current, present, in.currentEffects.contact, true, false);
			if (in.previousHistory)
			{
				AddEffectDraw(*result, *in.previousHistory, present, in.acceptedPreviousEffects.stream, false, true);
				AddEffectDraw(*result, *in.previousHistory, present, in.acceptedPreviousEffects.contact, true, true);
			}
			return result;
		}
		catch (const std::exception &error)
		{
			reason = error.what();
			return {};
		}
	}
} // namespace TerraEngine::Renderer::Vulkan
