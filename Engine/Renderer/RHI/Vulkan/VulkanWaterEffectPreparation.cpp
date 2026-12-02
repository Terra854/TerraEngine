#include "VulkanWaterEffects.h"
#include "Water/WaterSourceRenderDemand.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <unordered_set>
namespace TerraEngine::Renderer::Vulkan
{
	namespace
	{
		bool Finite(const WaterDraft::Float4 &v)
		{
			for (float x : v)
				if (!std::isfinite(x))
					return false;
			return true;
		}
		bool Canonical(const Scene::WorldPosition &p)
		{
			const auto n = Scene::NormalizeWorldPosition(p);
			return n.Succeeded() && n.position == p;
		}
		bool Valid(const Water::SourceTraversal::SourceKey &k)
		{
			return k.objectId != EMPTY_UUID && k.scene && k.objectGeneration && k.componentGeneration;
		}
		bool Nonsingular(const WaterDraft::Matrix4 &m)
		{
			// Fixed-size elimination checks malformed inputs once per copied view.
			// Actual projection provenance still belongs to the sealed native view.
			double a[4][4]{};
			for (unsigned row = 0; row < 4; ++row)
				for (unsigned col = 0; col < 4; ++col)
					a[row][col] = m[col * 4 + row];
			for (unsigned col = 0; col < 4; ++col)
			{
				unsigned pivot = col;
				for (unsigned row = col + 1; row < 4; ++row)
					if (std::abs(a[row][col]) > std::abs(a[pivot][col]))
						pivot = row;
				if (std::abs(a[pivot][col]) < 1e-20)
					return false;
				for (unsigned j = col; j < 4; ++j)
					std::swap(a[pivot][j], a[col][j]);
				for (unsigned row = col + 1; row < 4; ++row)
				{
					const auto scale = a[row][col] / a[col][col];
					for (unsigned j = col; j < 4; ++j)
						a[row][j] -= scale * a[col][j];
				}
			}
			return true;
		}

		// Exact capsule volume is monotonic in radius. Bounded bisection avoids
		// a guessed screen-space width and keeps the copied emitted volume.
		double Radius(double volume, double length)
		{
			constexpr double pi = 3.14159265358979323846;
			double low = 0, high = std::cbrt(volume * 3 / (4 * pi));
			for (unsigned i = 0; i < 48; ++i)
			{
				const auto r = (low + high) * .5;
				const auto v = pi * r * r * length + (4 * pi / 3) * r * r * r;
				if (v < volume)
					low = r;
				else
					high = r;
			}
			return (low + high) * .5;
		}
	} // namespace
	WaterEffectUploadResult PrepareWaterEffectUpload(const WaterEffectUploadRequest &r)
	{
		const auto fail = [](WaterEffectReason reason, const char *detail)
		{ return WaterEffectUploadResult{reason, {}, detail}; };
		if (r.historyReuseRequested)
			return fail(WaterEffectReason::HistoryUnavailable,
						"Transient current/vacated coverage is not commissioned; no history reuse.");
		const auto &s = r.sources;
		const auto &t = r.token;
		if (!s || !s->water || !Canonical(r.reference) || !t.frameId || !t.rendererGeneration || !t.backendGeneration ||
			!t.viewId || !t.targetGeneration || !t.waterEpoch || !t.publicationRevision || !r.maximumSegments ||
			r.maximumSegments > 8192 || s->rows.size() > 32)
			return fail(WaterEffectReason::Invalid, "Missing immutable source/view/token or bounded capacity.");
		if (s->water->publicationRevision != t.publicationRevision || s->water->time.epoch != t.waterEpoch ||
			s->water->time.tick != t.waterTick)
			return fail(WaterEffectReason::Stale, "Copied Water publication/time differs from native token.");
		if (!r.view.extentAndCount[0] || !r.view.extentAndCount[1] || r.view.extentAndCount[0] > 16384 ||
			r.view.extentAndCount[1] > 16384 || r.view.cameraLocal[3] != 1 || r.view.extentAndCount[2] ||
			r.view.extentAndCount[3] ||
			r.view.recordingTokens != WaterDraft::UInt4{unsigned(t.frameId), unsigned(t.frameId >> 32), 0, 0})
			return fail(WaterEffectReason::Invalid, "View extent/frame must be exact; source count is produced here.");
		for (float x : r.view.currentRasterViewProjection)
			if (!std::isfinite(x))
				return fail(WaterEffectReason::Invalid, "Nonfinite raster matrix.");
		if (!Nonsingular(r.view.currentRasterViewProjection))
			return fail(WaterEffectReason::Invalid, "Singular raster matrix.");
		if (!Finite(r.colorOpacity) || r.colorOpacity[0] < 0 || r.colorOpacity[1] < 0 || r.colorOpacity[2] < 0 ||
			r.colorOpacity[3] < 0 || r.colorOpacity[3] > 1 || !Finite(r.view.cameraLocal) ||
			!Finite(r.view.directionToLightIntensity) || !Finite(r.view.lightRadiance) ||
			!Finite(r.view.ambientRadiance))
			return fail(WaterEffectReason::Invalid, "Nonfinite or invalid copied appearance/lighting.");
		auto out = std::make_shared<WaterEffectUpload>();
		out->sources = s;
		out->reference = r.reference;
		out->token = t;
		out->view = r.view;
		std::unordered_set<UUID> sourceIds;
		for (std::size_t rowIndex = 0; rowIndex < s->rows.size(); ++rowIndex)
		{
			const auto &row = s->rows[rowIndex];
			if (!sourceIds.insert(row.source.objectId).second)
				return fail(WaterEffectReason::Invalid, "Duplicate source object in retained frame.");
			// A different provider can be pending without withholding this
			// row's exact completed parcels. Skip every unaccepted row.
			if (!Water::IsRenderableWaterSourceRow(*s->water, row))
				continue;
			if (!row.state || !row.state->recipe || !Valid(row.source) || row.source != row.state->recipe->source ||
				row.source.scene != s->water->sceneGeneration || !row.frame.IsValid() ||
				row.state->lastStep.frame != row.frame || row.state->lastStep.source != row.source ||
				!row.state->lastStep.world.IsValid() || !row.state->lastStep.providerTick ||
				!std::isfinite(row.state->endProviderSeconds))
				return fail(WaterEffectReason::Stale, "Source recipe/provider frame/lifetime differs.");
			std::unordered_set<std::uint64_t> sequences;
			for (const auto &p : row.state->parcels)
			{
				if (out->segments.size() >= r.maximumSegments)
					return fail(WaterEffectReason::Capacity, "Source segment budget exceeded; no partial packet.");
				if (!p.emission || !p.emission->recipe || p.emission->recipe->source != row.source ||
					!p.emission->sequence || !Canonical(p.head) || !Canonical(p.tail) ||
					!std::isfinite(p.emission->providerBirthSeconds) || !std::isfinite(p.emission->durationSeconds) ||
					p.emission->durationSeconds <= 0 || !std::isfinite(p.emission->volumeCubicMetres) ||
					p.emission->volumeCubicMetres <= 0 || !std::isfinite(p.headAgeSeconds) || p.headAgeSeconds < 0)
					return fail(WaterEffectReason::Invalid, "Invalid emitted parcel or canonical endpoint.");
				if (!sequences.insert(p.emission->sequence).second)
					return fail(WaterEffectReason::Invalid, "Duplicate source emission sequence.");
				const auto head = Scene::LocalizeWorldPosition(p.head, r.reference,
															   Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				const auto tail = Scene::LocalizeWorldPosition(p.tail, r.reference,
															   Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				if (!head.Succeeded() || !tail.Succeeded())
					return fail(WaterEffectReason::UnsafeLocalRange, "Parcel exceeds exact view-local range.");
				const double length = glm::length(head.offsetMetres - tail.offsetMetres),
							 radius = Radius(p.emission->volumeCubicMetres, length);
				if (!std::isfinite(radius) || radius < 1e-5 || radius > 1)
					return fail(WaterEffectReason::Invalid,
								"Metric capsule radius outside commissioned range; no clamp.");
				WaterEffectSegmentGpu gpu{};
				for (unsigned a = 0; a < 3; ++a)
				{
					gpu.tailRadius[a] = float(tail.offsetMetres[a]);
					gpu.headKind[a] = float(head.offsetMetres[a]);
				}
				gpu.tailRadius[3] = float(radius);
				gpu.headKind[3] = length < 1e-6 ? 1.0f : 0.0f;
				gpu.colorOpacity = r.colorOpacity;
				gpu.previousTail = gpu.tailRadius;
				gpu.previousHead = gpu.headKind; // Invalid until actual prior render/coverage exists.
				gpu.sourceFlags = {unsigned(rowIndex), unsigned(p.emission->sequence),
								   unsigned(p.emission->sequence >> 32), 0};
				out->segments.push_back(gpu);
				out->sourceRows.push_back({rowIndex, p.emission, row.state->lastStep, p.head, p.tail});
			}
			for (std::size_t impactIndex = 0; impactIndex < row.impacts.size(); ++impactIndex)
			{
				const auto &hit = row.impacts[impactIndex];
				const auto &surface = hit.surface;
				// The parent frame publication retains the exact accepted sampled
				// Water root once. A lagged event cannot be certified by newest water.
				const auto body = std::find_if(s->water->bodies.begin(), s->water->bodies.end(),
											   [&](const auto &b)
											   {
												   return b && b->enabled && b->identity == surface.identity &&
														  b->componentGeneration == hit.bodyComponentGeneration;
											   });
				if (!hit.emission || !hit.emission->recipe || hit.emission->recipe->source != row.source ||
					hit.key.source != row.source || !hit.emission->sequence ||
					hit.key.segmentSequence != hit.emission->sequence || hit.key.frame != row.frame ||
					hit.key.world != row.state->lastStep.world ||
					hit.key.providerTick != row.state->lastStep.providerTick ||
					hit.publicationRevision != s->water->publicationRevision ||
					surface.time.epoch != s->water->time.epoch || surface.time.tick != s->water->time.tick ||
					body == s->water->bodies.end() || !Canonical(surface.surfacePosition) ||
					!std::isfinite(hit.emission->volumeCubicMetres) || hit.emission->volumeCubicMetres <= 0)
				{
					++out->unverifiedImpacts;
					continue;
				}
				if (!sequences.insert(hit.emission->sequence).second)
					return fail(WaterEffectReason::Invalid, "Duplicate active/impact emission sequence.");
				if (out->segments.size() >= r.maximumSegments)
					return fail(WaterEffectReason::Capacity,
								"Source/impact combined segment budget exceeded atomically.");
				const auto local = Scene::LocalizeWorldPosition(surface.surfacePosition, r.reference,
																Scene::kTransformSpaceMaximumRelativeRadiusMetres);
				const double radius = Radius(hit.emission->volumeCubicMetres, 0);
				if (!local.Succeeded() || !std::isfinite(radius) || radius < 1e-5 || radius > 1)
				{
					++out->unverifiedImpacts;
					continue;
				}
				WaterEffectSegmentGpu gpu{};
				for (unsigned a = 0; a < 3; ++a)
					gpu.tailRadius[a] = gpu.headKind[a] = float(local.offsetMetres[a]);
				gpu.tailRadius[3] = float(radius);
				gpu.headKind[3] = 2;
				gpu.colorOpacity = r.colorOpacity;
				gpu.previousTail = gpu.tailRadius;
				gpu.previousHead = gpu.headKind;
				gpu.sourceFlags = {unsigned(rowIndex), unsigned(hit.emission->sequence),
								   unsigned(hit.emission->sequence >> 32), 0};
				out->segments.push_back(gpu);
				out->sourceRows.push_back(
					{rowIndex, hit.emission, hit.key, surface.surfacePosition, surface.surfacePosition, impactIndex});
			}
		}
		// Stable far-to-near center ordering bounds ordinary transparent overlap.
		// Intersecting capsules still need a future stronger transparency policy.
		std::vector<std::size_t> order(out->segments.size());
		std::iota(order.begin(), order.end(), 0);
		const auto depth = [&](std::size_t i)
		{
			const auto &p = out->segments[i];
			const auto &m = r.view.currentRasterViewProjection;
			const double x = (double(p.tailRadius[0]) + p.headKind[0]) * .5,
						 y = (double(p.tailRadius[1]) + p.headKind[1]) * .5,
						 z = (double(p.tailRadius[2]) + p.headKind[2]) * .5;
			const double w = m[3] * x + m[7] * y + m[11] * z + m[15], clipZ = m[2] * x + m[6] * y + m[10] * z + m[14];
			return w > 1e-12 ? clipZ / w : std::numeric_limits<double>::infinity();
		};
		std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return depth(a) > depth(b); });
		auto segments = std::move(out->segments);
		auto owners = std::move(out->sourceRows);
		out->segments.reserve(order.size());
		out->sourceRows.reserve(order.size());
		for (auto i : order)
		{
			out->segments.push_back(segments[i]);
			out->sourceRows.push_back(std::move(owners[i]));
		}

		out->view.extentAndCount[2] = unsigned(out->segments.size());
		if (out->segments.empty())
			return {WaterEffectReason::Empty, out, "No active parcel geometry; no native effect resource required."};
		return {WaterEffectReason::Ready, out,
				out->unverifiedImpacts ? "Unverified lagged/unsupported impact rows were retained but not rendered."
									   : ""};
	}
} // namespace TerraEngine::Renderer::Vulkan
