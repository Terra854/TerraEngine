// Keep typed Physics headers before the legacy Windows shared-file reader; its min/max macros must not enter their
// declarations.
#include "Water/WaterSourceRuntime.h"
#include "WaterVisibleDepthNormalScope.h"
#include "WaterCoastMeasurements.h"
#include "Renderer/Frame/WaterOceanViewPreparation.h"
#include "Renderer/RHI/Vulkan/WaterSpillGeometry.h"
#include "Water/WaterOutdoorPreparation.h"
#include "Tests/Support/PostProcessing/GraphicsFixtureFileRead.h"
#include "WaterNativeTrace.h"
#include <algorithm>
#include <bcrypt.h>
#include <charconv>
#include <cstring>
#include <set>
#include <stdexcept>
namespace TerraEngine::TestSupport::WaterVisible
{
namespace
{
using Json = nlohmann::json;
void Require(bool ok, const char *message)
{
	if (!ok)
		throw std::runtime_error(message);
}
std::string VisibleHash(std::span<const std::uint8_t> bytes)
{
#ifdef _WIN32
	struct Algorithm
	{
		BCRYPT_ALG_HANDLE handle = nullptr;
		~Algorithm()
		{
			if (handle)
				BCryptCloseAlgorithmProvider(handle, 0);
		}
	} algorithm;
	Require(BCryptOpenAlgorithmProvider(&algorithm.handle, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
			"SHA256 provider failed.");
	DWORD length = 0, returned = 0;
	Require(BCryptGetProperty(algorithm.handle, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&length), sizeof(length),
							  &returned, 0) >= 0,
			"SHA256 storage query failed.");
	std::vector<std::uint8_t> storage(length);
	struct Digest
	{
		BCRYPT_HASH_HANDLE handle = nullptr;
		~Digest()
		{
			if (handle)
				BCryptDestroyHash(handle);
		}
	} digest;
	Require(BCryptCreateHash(algorithm.handle, &digest.handle, storage.data(), length, nullptr, 0, 0) >= 0,
			"SHA256 initialization failed.");
	for (std::size_t offset = 0; offset < bytes.size();)
	{
		const auto count = static_cast<ULONG>((std::min)(bytes.size() - offset, std::size_t(1u << 20)));
		Require(BCryptHashData(digest.handle, const_cast<PUCHAR>(bytes.data() + offset), count, 0) >= 0,
				"SHA256 update failed.");
		offset += count;
	}
	std::array<std::uint8_t, 32> result{};
	Require(BCryptFinishHash(digest.handle, result.data(), 32, 0) >= 0, "SHA256 finalization failed.");
	constexpr char hex[] = "0123456789abcdef";
	std::string text;
	for (const auto value : result)
	{
		text += hex[value >> 4];
		text += hex[value & 15];
	}
	return text;
#else
	(void)bytes;
	throw std::runtime_error("The installed matrix witness requires the Windows SHA-256 provider.");
#endif
}
std::string VisibleHash(std::string_view bytes)
{
	return VisibleHash({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
}

std::uint64_t U64(const Json &value)
{
	Require(value.is_string(), "Exact uint64 fields must be decimal strings.");
	const auto text = value.get<std::string>();
	std::uint64_t result = 0;
	const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
	Require(!text.empty() && parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size(),
			"Invalid decimal uint64.");
	return result;
}
bool SafeName(std::string_view s)
{
	return !s.empty() && s.size() <= 96 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
		return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
	});
}
Json World(const Scene::WorldPosition &p)
{
	return {{"cell", {std::to_string(p.cell.x), std::to_string(p.cell.y), std::to_string(p.cell.z)}},
			{"offsetMetres", {p.offsetMetres.x, p.offsetMetres.y, p.offsetMetres.z}}};
}
Json Stamp(const Water::WaterSurfaceState &p)
{
	return {{"sceneGeneration", std::to_string(p.sceneGeneration)},
			{"publicationRevision", std::to_string(p.publicationRevision)},
			{"epoch", std::to_string(p.time.epoch)},
			{"tick", std::to_string(p.time.tick)},
			{"secondsBits", std::to_string(std::bit_cast<std::uint64_t>(p.time.seconds))}};
}
Json Body(const Water::WaterPreparedBody &b)
{
	return {{"objectId", ToHexString(b.identity.objectId)},
			{"sceneGeneration", std::to_string(b.identity.sceneGeneration)},
			{"objectGeneration", std::to_string(b.identity.objectGeneration)},
			{"authoredRevision", std::to_string(b.identity.authoredRevision)},
			{"componentGeneration", std::to_string(b.componentGeneration)},
			{"transformRevision", std::to_string(b.transformRevision)}};
}
// Describe only actual retained draw owners. Ocean has no finite stand-in:
// preserve every exclusion/cutout and the exact camera-local clipped mesh.
Json Ring(const Water::WaterPreparedBoundary& b)
{
	Json outer=Json::array(),holes=Json::array();
	for(const auto& p:b.outer.vertices)outer.push_back({p.x,p.y});
	for(const auto& h:b.cutouts){Json vertices=Json::array();for(const auto& p:h.vertices)vertices.push_back({p.x,p.y});holes.push_back(std::move(vertices));}
	return {{"waterlineOrigin",World(b.waterlineOrigin)},{"outer",std::move(outer)},{"cutouts",std::move(holes)},{"cutoutCount",b.cutouts.size()}};
}
Json ActualGeometry(const Renderer::Vulkan::WaterSurfaceUpload& u)
{
	Require(u.preparedBodyRows.size()==1&&u.renderedRows.size()==1&&u.bodies.size()==1,"Geometry requires one exact compact draw row.");
	const auto& body=u.preparedBodyRows[0];const auto& row=u.renderedRows[0];
	Require(body&&row.body==body,"Geometry row has a stale body.");
	const auto* base=&u;
	if(u.spillBase){
		base=u.spillBase.get();const auto& mesh=row.spillGeometry;
		Require(!base->spillBase&&base->spillNormals.empty()&&base->token==u.token&&base->publication.current==u.publication.current
			&&!base->vertices.empty()&&!base->triangles.empty()
			&&base->currentReference==u.currentReference&&base->preparedBodyRows.size()==1&&base->preparedBodyRows[0]==body
			&&base->renderedRows.size()==1&&!base->renderedRows[0].spillGeometry&&mesh&&mesh->source
			&&mesh->key.token==u.token&&mesh->source->publication==u.publication.current&&mesh->source->body==body
			&&u.spillNormals.size()==u.vertices.size()&&u.vertices.size()==base->vertices.size()+mesh->vertices.size()
			&&mesh->normals.size()==mesh->vertices.size()&&u.triangles.size()==base->triangles.size()+mesh->triangles.size(),"Spill witness lacks its exact same-frame immutable base/source.");
		Require(std::memcmp(u.vertices.data(),base->vertices.data(),base->vertices.size()*sizeof(u.vertices[0]))==0
			&&std::memcmp(u.vertices.data()+base->vertices.size(),mesh->vertices.data(),mesh->vertices.size()*sizeof(u.vertices[0]))==0
			&&std::memcmp(u.triangles.data(),base->triangles.data(),base->triangles.size()*sizeof(u.triangles[0]))==0,
			"Actual spill draw does not preserve the native base/append geometry bytes.");
		for(std::size_t i=0;i<mesh->triangles.size();++i){const auto& actual=u.triangles[base->triangles.size()+i].indicesAndBody;
			for(unsigned c=0;c<3;++c)Require(actual[c]==mesh->triangles[i].indicesAndBody[c]+base->vertices.size(),"Spill primitive offset differs from its retained clipped mesh.");
			Require(actual[3]==0,"Single-body spill primitive addresses a foreign compact row.");}
		for(std::size_t i=0;i<base->vertices.size();++i)Require(u.spillNormals[i]==Renderer::Vulkan::WaterDraft::Float4{},"Base Water unexpectedly borrows a spill full normal.");
		for(std::size_t i=0;i<mesh->normals.size();++i)Require(u.spillNormals[base->vertices.size()+i]==mesh->normals[i].normalAndValid,"Spill full-normal sidecar differs from the actual retained mesh.");
	}else Require(u.spillNormals.empty()&&!row.spillGeometry,"Spill witness has no retained immutable base.");
	Require(u.publication.current&&std::find(u.publication.current->bodies.begin(),u.publication.current->bodies.end(),body)!=u.publication.current->bodies.end(),"Rendered body is not retained by this actual Runtime publication.");
	Json out;Json resources=Json::array();for(const auto& resource:body->resources)resources.push_back({{"assetId",ToHexString(resource.assetId)},{"generation",std::to_string(resource.generation)}});out["resources"]=std::move(resources);out["preset"]=body->outdoor?static_cast<unsigned>(body->outdoor->preset):0u;
	if(body->outdoor){
		out["shoreDepth"]=body->outdoor->shoreDepth?Json{{"assetId",ToHexString(body->outdoor->shoreDepth->identity.assetId)},{"generation",std::to_string(body->outdoor->shoreDepth->identity.generation)}}:Json(nullptr);
		out["waveFieldPresent"]=bool(body->outdoor->waveField);out["waveDisplacement"]=body->outdoor->waveField&&body->outdoor->waveField->HasDisplacement();
		Require(Water::MatchesWaterOutdoorBody(*body),"Outdoor body retained resource/identity does not match.");Require(body->outdoor->preset==Water::WaterPreset::Lake||body->outdoor->preset==Water::WaterPreset::Ocean,"River is outside the planar gradient witness.");}
	if(row.oceanGeometry){
		const auto& g=*row.oceanGeometry;
		Require(body->outdoor&&body->outdoor->preset==Water::WaterPreset::Ocean&&g.body==body&&g.state==u.publication.current&&g.topology&&g.topology->boundary==body->outdoor->ocean&&g.reference.canonicalOrigin==u.currentReference&&g.reference.frameId==u.token.frameId&&g.reference.viewId==u.token.viewId,"Ocean geometry is not from this exact sealed view/publication.");
		Require(!g.canonicalVertices.empty()&&g.canonicalVertices.size()==base->vertices.size()&&!g.triangles.empty()&&g.triangles.size()==base->triangles.size(),"Ocean original clipped geometry count differs from actual base draw.");
		for(std::size_t a=0;a<3;++a)Require(u.bodies[0].currentOriginLocal[a]==g.localGeometryOrigin[a],"Ocean compact origin differs from actual geometry origin.");
		out["conservativeShoreGuardMetres"]=g.conservativeShoreGuardMetres;out["maximumConservativeShoreOcclusionMetres"]=g.maximumConservativeShoreOcclusionMetres;
		out["kind"]="Ocean";out["geometryOrigin"]=World(g.geometryOrigin);out["seaLevel"]=World(body->outdoor->ocean->seaLevel);
		Json exclusions=Json::array();for(const auto& e:body->outdoor->ocean->exclusions){Require(bool(e),"Missing Ocean exclusion owner.");exclusions.push_back(Ring(*e));}out["exclusions"]=std::move(exclusions);
	}else{
		Require(body->boundary&&(!body->outdoor||body->outdoor->preset==Water::WaterPreset::Lake),"Finite geometry lacks actual boundary.");
		out["kind"]=body->outdoor?"Lake":"Pool";out["boundary"]=Ring(*body->boundary);
	}
	// Current-only fields avoid accidentally pinning an unrelated accepted-prior
	// frame. The scope separately pins Runtime time and all native target facts.
	std::string current;for(const auto& v:u.vertices){current.append(reinterpret_cast<const char*>(&v.currentPosition),sizeof(v.currentPosition));current.append(reinterpret_cast<const char*>(&v.currentSurface),sizeof(v.currentSurface));}
	current.append(reinterpret_cast<const char*>(u.triangles.data()),u.triangles.size()*sizeof(u.triangles[0]));
	if(!u.spillNormals.empty())current.append(reinterpret_cast<const char*>(u.spillNormals.data()),u.spillNormals.size()*sizeof(u.spillNormals[0]));
	out["currentMeshSha256"]=VisibleHash(current);out["vertexCount"]=u.vertices.size();out["triangleCount"]=u.triangles.size();
	if(u.spillBase)out["spillAppend"]={{"baseVertexCount",base->vertices.size()},{"baseTriangleCount",base->triangles.size()},
		{"spillVertexCount",u.vertices.size()-base->vertices.size()},{"spillTriangleCount",u.triangles.size()-base->triangles.size()},
		{"normalSidecarCount",u.spillNormals.size()}};
	return out;
}
} // namespace
std::string VisibleSha256(std::string_view bytes)
{
	return VisibleHash(bytes);
}
std::optional<FrozenScope> AdmitFrozenScope(std::string bytes, std::string digest, const ScopeContext &c,
											std::string &reason)
{
	try
	{
		Require(bytes.size() <= 64u * 1024u && digest.size() == 64 && VisibleHash(bytes) == digest,
				"Frozen scope SHA256/size differs.");
		const auto j = Json::parse(bytes);
		ValidateCoastMeasurementRequest(j);
		const auto &n = c.native;
		const auto &u = n.observer.upload;
		Require(j.at("schemaVersion") == 1 && j.at("fixtureId") == "water-visible-depth-normal-v1",
				"Wrong original-depth scope version.");
		Require(SafeName(c.runNonce) && SafeName(c.bootId) && SafeName(j.at("cohortId").get<std::string>()) &&
					c.levelSha256.size() == 64,
				"Missing bounded frozen identity.");
		Require(j.at("runNonce") == c.runNonce && j.at("bootId") == c.bootId && j.at("hostType") == c.hostType &&
					j.at("levelSha256") == c.levelSha256,
				"Scope does not identify this loaded frozen level/boot.");
		Require(((n.ordinarySceneView&&c.hostType=="EditorSceneView")||(n.ordinaryGameView&&(c.hostType=="EditorGameView"||c.hostType=="ExportedRuntime")))&&!n.dedicatedCapture&&c.aaMode==0&&c.upscalingMode==0&&!c.rateAttachment&&!c.underwaterVolume,"First witness supports original runtime Scene/Game 1x AAOff only.");
		Require(u&&c.runtimePublication&&c.runtimePublication==u->publication.current,"Visible upload does not retain the actual current Runtime query owner.");
			Require(u && u->publication.current && CompleteToken(u->token) &&
					u->identityMode == Renderer::Vulkan::WaterIdentityMode::RequireTypedWater,
				"Missing exact typed native upload.");
		// Source optics are separately commissioned from the actual retained
		// current packet; a global nonempty Source publication is insufficient.
		std::string sourceReason;
		Require(!u->publication.sources || u->publication.sources->rows.empty() || QualifiesSourceObservation(n,sourceReason),
				"Source rows need an exact commissioned source optical packet.");
		Require(u->bodies.size() == 1 && u->renderedRows.size() == 1 &&
					u->preparedBodyRows.size() == 1,
				"Scope requires one retained compact Water body.");
		const auto &body = u->preparedBodyRows[0];
		const auto &row = u->renderedRows[0];
		Require(u->publication.current->sceneGeneration && std::isfinite(u->publication.current->time.seconds) &&
					u->publication.current->time.seconds >= 0,
				"Actual frozen Water stamp is invalid.");
		for (float value : u->view.currentRasterViewProjection)
			Require(std::isfinite(value), "Actual raster matrix is nonfinite.");
		for (float value : u->view.inverseCurrentRasterViewProjection)
			Require(std::isfinite(value), "Actual inverse raster matrix is nonfinite.");
		for (float value : u->view.jitterUV)
			Require(std::isfinite(value), "Actual native jitter is nonfinite.");
		Require(body && body->identity.objectId != EMPTY_UUID && body->identity.objectGeneration &&
					body->identity.authoredRevision && body->componentGeneration && body->transformRevision &&
					body->identity.sceneGeneration == u->publication.current->sceneGeneration &&
					row.body == body,
				"Actual rendered row is not the pinned supported body.");
		const auto geometry=ActualGeometry(*u);
		if(body->outdoor)Require(j.at("renderedGeometry")==geometry,"Exact outdoor mesh/exclusions/resource owner changed.");
		Require(j.at("waterStamp") == Stamp(*u->publication.current) && j.at("body") == Body(*body) &&
					j.at("reference") == World(u->currentReference),
				"Frozen Water owner/stamp/reference differs.");
		const auto &t = n.observer.target;
		const auto &k = u->token;
		Require(t.owner && t.depth.samples == VK_SAMPLE_COUNT_1_BIT && t.identity.samples == VK_SAMPLE_COUNT_1_BIT &&
					t.color.samples == VK_SAMPLE_COUNT_1_BIT,
				"Actual native target is not retained 1x.");
		Require(t.rendererGeneration == k.rendererGeneration && t.backendGeneration == k.backendGeneration &&
					t.viewId == k.viewId && t.targetGeneration == k.targetGeneration,
				"Actual upload/target lifetime differs.");
		Require(U64(j.at("rendererGeneration")) == k.rendererGeneration &&
					U64(j.at("backendGeneration")) == k.backendGeneration && U64(j.at("viewId")) == k.viewId &&
					U64(j.at("targetGeneration")) == k.targetGeneration,
				"Pinned native view lifetime differs.");
		Require(j.at("extent") == Json::array({t.depth.extent.width, t.depth.extent.height}) && t.depth.extent.width &&
					t.depth.extent.height && t.depth.extent.width <= 16384 && t.depth.extent.height <= 16384 &&
					u->view.extents[0] == t.depth.extent.width && u->view.extents[1] == t.depth.extent.height,
				"Actual raster extent differs.");
		// Pin the actual projection/reference/raster facts, not a transient native
		// frame counter. Every output separately archives the whole GPU view.
		std::string raster;
		const auto append = [&](const auto &v) { raster.append(reinterpret_cast<const char *>(&v), sizeof(v)); };
		append(u->view.currentRasterViewProjection);
		append(u->view.inverseCurrentRasterViewProjection);
		append(u->view.jitterUV);
		append(u->view.extents);
		Require(j.at("rasterViewSha256") == VisibleHash(raster),
				"Pinned exact raster projection/jitter/extent differs.");
		const auto pipeline = Renderer::Vulkan::ReadWaterVisiblePipelineSource(n.originalPipeline);
		Require(pipeline && pipeline->configuration.target.owner == t.owner &&
					pipeline->configuration.target.targetGeneration == t.targetGeneration &&
					pipeline->configuration.spillNormals==bool(u->spillBase) &&
					(row.oceanGeometry ? (pipeline->configuration.oceanFamily==Renderer::Vulkan::OceanShapeMode::Unbounded||pipeline->configuration.oceanFamily==Renderer::Vulkan::OceanShapeMode::RectangleUnion) : pipeline->configuration.oceanFamily==Renderer::Vulkan::OceanShapeMode::LegacyFinite),
				"Actual pipeline family is unsupported/unretained.");
		FrozenScope scope;
		scope.sha256 = digest;
		scope.bytes = std::move(bytes);
		scope.document = j;
		scope.cohortId = j.at("cohortId");
		scope.upload = u;
		std::set<std::pair<std::uint32_t, std::uint32_t>> unique;
		const auto &pixels = j.at("pixels");
		Require(pixels.is_array() && !pixels.empty() && pixels.size() <= kMaximumPixels,
				"Pixel cohort exceeds fixed observer bounds.");
		for (const auto &p : pixels)
		{
			Require(p.is_array() && p.size() == 2 && p[0].is_number_unsigned() && p[1].is_number_unsigned(),
					"Pixel coordinates must be exact uint32 pairs.");
			const auto x = p[0].get<std::uint64_t>(), y = p[1].get<std::uint64_t>();
			Require(x < t.depth.extent.width && y < t.depth.extent.height &&
						unique.emplace(std::uint32_t(x), std::uint32_t(y)).second,
					"Pixel is out of bounds or duplicated.");
			scope.pixels.push_back({std::uint32_t(x), std::uint32_t(y)});
		}
		return scope;
	}
	catch (const std::exception &e)
	{
		reason = e.what();
		return {};
	}
}
	std::optional<Json> DescribeFrozenScopeOffer(const ScopeContext& c,std::string& reason)
	{
		try {
			const auto& u=c.native.observer.upload;if(!u||!u->publication.current||u->preparedBodyRows.size()!=1||!u->preparedBodyRows[0])return {};
			const auto&t=c.native.observer.target;const auto&k=u->token;
			std::string raster;const auto append=[&](const auto& v){raster.append(reinterpret_cast<const char*>(&v),sizeof(v));};append(u->view.currentRasterViewProjection);append(u->view.inverseCurrentRasterViewProjection);append(u->view.jitterUV);append(u->view.extents);
			Json j={{"schemaVersion",1},{"fixtureId","water-visible-depth-normal-v1"},{"runNonce",c.runNonce},{"bootId",c.bootId},{"hostType",c.hostType},{"levelSha256",c.levelSha256},{"cohortId","offer-only"},{"waterStamp",Stamp(*u->publication.current)},{"body",Body(*u->preparedBodyRows[0])},{"reference",World(u->currentReference)},{"rendererGeneration",std::to_string(k.rendererGeneration)},{"backendGeneration",std::to_string(k.backendGeneration)},{"viewId",std::to_string(k.viewId)},{"targetGeneration",std::to_string(k.targetGeneration)},{"extent",{t.depth.extent.width,t.depth.extent.height}},{"rasterViewSha256",VisibleHash(raster)},{"pixels",Json::array({Json::array({0u,0u})})}};
			if(u->preparedBodyRows[0]->outdoor)j["renderedGeometry"]=ActualGeometry(*u);
			const auto bytes=j.dump();if(!AdmitFrozenScope(bytes,VisibleHash(bytes),c,reason))return {};
			j.erase("cohortId");j.erase("pixels");
			Json matrix=Json::array();for(float value:u->view.currentRasterViewProjection)matrix.push_back(std::bit_cast<std::uint32_t>(value));
			Json result={{"schemaVersion",1},{"fixtureId","water-visible-depth-normal-offer-v1"},{"status","UnverifiedOffer"},{"currentRasterViewProjectionFloat32Bits",std::move(matrix)},{"scopeTemplate",std::move(j)}};
			if(u->preparedBodyRows[0]->boundary)result["finiteBoundary"]=Ring(*u->preparedBodyRows[0]->boundary);
			return result;
		}catch(const std::exception&e){reason=e.what();return {};}
	}

std::optional<FrozenScope> ReadFrozenScope(const std::filesystem::path &root, std::string sha, const ScopeContext &c,
										   std::string &reason)
{
	try
	{
		Require(WaterNativeTrace::Enabled() && root.is_absolute() && std::filesystem::is_directory(root),
				"Original-depth trace root is not explicitly opted in/existing.");
		for (auto p = root; !p.empty(); p = p.parent_path())
		{
			const auto a = GetFileAttributesW(p.c_str());
			Require(a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT),
					"Witness root uses an unavailable/reparse ancestor.");
			if (p == p.parent_path())
				break;
		}
		const auto path = root / "water-visible-scope.json";
		const auto attr = GetFileAttributesW(path.c_str());
		Require(attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT),
				"Scope file uses a reparse point.");
		auto bytes = ReadGraphicsFixtureFile(path, 64u * 1024u);
		Require(bool(bytes), "Frozen original-depth scope is missing/oversized.");
		auto scope = AdmitFrozenScope(std::move(*bytes), std::move(sha), c, reason);
		if (scope)
			scope->root = root;
		return scope;
	}
	catch (const std::exception &e)
	{
		reason = e.what();
		return {};
	}
}
Json DescribeFrozenObservation(const FrozenScope &scope, const Observation &o)
{
	Require(o.upload == scope.upload && o.upload && o.upload->publication.current &&
				o.samples == VK_SAMPLE_COUNT_1_BIT &&
				scope.document.at("extent") == Json::array({o.extent.width, o.extent.height}) &&
				o.requestedPixels == scope.pixels && o.records.size() == scope.pixels.size() &&
				o.submission.token == scope.upload->token && MatchesCompletion(o.submission, o.submission),
			"Completed observation differs from admitted cohort.");
	Json out = {{"schemaVersion", 1},
				{"fixtureId", "water-visible-depth-normal-native-v1"},
				{"scopeSha256", scope.sha256},
				{"scope", scope.document},
				{"frameId", std::to_string(o.submission.token.frameId)},
				{"completionSerial", std::to_string(o.submission.serial)},
				{"waterStamp", Stamp(*o.upload->publication.current)},
				{"records", Json::array()}};
	out["viewGpuSha256"] =
		VisibleHash(std::string_view(reinterpret_cast<const char *>(&o.upload->view), sizeof(o.upload->view)));
	out["viewGpuBytes"] = Json::array();
	for (const auto b : std::span(reinterpret_cast<const unsigned char *>(&o.upload->view), sizeof(o.upload->view)))
		out["viewGpuBytes"].push_back(b);
	glm::dmat4 inverse{1};
	for (std::size_t c = 0; c < 4; ++c)
		for (std::size_t r = 0; r < 4; ++r)
			inverse[c][r] = o.upload->view.inverseCurrentRasterViewProjection[c * 4 + r];
	for (std::size_t i = 0; i < o.records.size(); ++i)
	{
		const auto &r = o.records[i];
		const auto &key = o.upload->bodies[0].nativeIdentity;
		const bool correlated = Correlates(r, o.submission.token, scope.pixels[i], 0, 1) && r.identity[1] == key[1] &&
								r.identity[2] == key[2] && r.identity[3] == key[3];
		Json row = {{"index", i},
					{"location", r.location},
					{"identity", r.identity},
					{"positionNativeDepth", r.positionNativeDepth},
					{"normalShaderDepth", r.normalShaderDepth},
					{"rasterFrame", r.rasterFrame},
					{"status", r.status},
					{"correlated", correlated},
					{"queryPosition", nullptr}};
		// Query coordinates come solely from original native D32 and actual
		// FragCoord. Shader interpolated positions are archived diagnostics only.
		if (correlated)
		{
			const double x = std::bit_cast<float>(r.rasterFrame[0]), y = std::bit_cast<float>(r.rasterFrame[1]);
			const auto h = inverse * glm::dvec4(x / o.extent.width * 2 - 1, y / o.extent.height * 2 - 1,
												r.positionNativeDepth[3], 1);
			if (std::isfinite(h.x) && std::isfinite(h.y) && std::isfinite(h.z) && std::isfinite(h.w) &&
				std::abs(h.w) > 1e-12)
			{
				const auto p =
					Scene::ApplyWorldDelta(o.upload->currentReference, Scene::WorldDelta{{}, glm::dvec3(h) / h.w});
				if (p.Succeeded())
					row["queryPosition"] = World(p.position);
			}
		}
		out["records"].push_back(std::move(row));
	}
	return out;
}
} // namespace TerraEngine::TestSupport::WaterVisible
