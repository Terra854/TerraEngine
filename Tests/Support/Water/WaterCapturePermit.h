// Testing-only permits for extra normal-camera readbacks. No renderer settings,
// simulation clock, graphics history or output image is modified by this helper.
#pragma once
#include "Tests/Support/PostProcessing/GraphicsFixtureFileRead.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace TerraEngine::TestSupport::WaterCapture
{
	struct Candidate
	{
		std::uint64_t project=0, play=0, renderer=0, backend=0, scene=0;
		std::string cameraId;
		std::uint64_t objectGeneration=0, componentGeneration=0, bindingGeneration=0;
		std::uint32_t viewType=0, outputKind=0, outputId=0;
		std::uint64_t viewLifetime=0, referenceViewId=0, frame=0, settingsRevision=0;
		std::uint64_t waterEpoch=0, waterTick=0, waterRevision=0;
		// These are immutable CPU event inputs, never a claim about GPU draws.
		std::vector<std::string> currentWakeSources;
	};
	struct Permit
	{
		std::string runNonce, rawBytes, currentWakeSourceId;
		std::uint64_t id=0, minimumFrame=0, maximumFrame=0, minimumTick=0, maximumTick=0;
		std::uint32_t captureCount=0;
		Candidate scope;
	};
	inline void Need(bool value, const char* reason) { if(!value) throw std::runtime_error(reason); }
	inline bool HexId(const std::string& value) noexcept
	{
		return value.size()==32 && value.find_first_not_of("0123456789abcdef")==std::string::npos
			&& value.find_first_not_of('0')!=std::string::npos;
	}
	inline std::uint64_t Number(const nlohmann::json& row, const char* key, bool zero=false)
	{
		const auto& field=row.at(key); Need(field.is_string(), "Permit integers must be exact decimal strings.");
		const auto text=field.get<std::string>(); std::uint64_t result=0;
		Need(!text.empty() && (text.size()==1 || text.front()!='0'), "Noncanonical permit integer.");
		const auto parsed=std::from_chars(text.data(),text.data()+text.size(),result);
		Need(parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() && (zero || result), "Invalid permit integer.");
		return result;
	}
	inline Permit Parse(const std::string& bytes, const std::string& nonce)
	{
		Need(bytes.size()<=16384, "Capture permit exceeds 16 KiB.");
		// Duplicate keys must not choose a different scope in another reader.
		std::vector<std::string> keys;
		auto row=nlohmann::json::parse(bytes,[&](int,nlohmann::json::parse_event_t event,nlohmann::json& value) {
			if(event==nlohmann::json::parse_event_t::key) { const auto key=value.get<std::string>();
				Need(std::find(keys.begin(),keys.end(),key)==keys.end(),"Duplicate capture permit key."); keys.push_back(key); }
			return true;
		});
		Need(row.is_object() && row.at("schemaVersion")==1 && row.at("fixtureId")=="water-frame-capture-permit-v1", "Wrong capture permit schema.");
		static const std::vector<std::string> allowed={"schemaVersion","fixtureId","runNonce","permitId","project","play","renderer","backend","scene","cameraId","objectGeneration","componentGeneration","bindingGeneration","viewType","outputKind","outputId","viewLifetime","referenceViewId","waterEpoch","minimumWaterTick","maximumWaterTick","minimumFrame","maximumFrame","captureCount","currentWakeSourceId"};
		for(const auto& key:keys) Need(std::find(allowed.begin(),allowed.end(),key)!=allowed.end(),"Unknown capture permit key.");
		Permit p; p.rawBytes=bytes; p.runNonce=row.at("runNonce").get<std::string>();
		Need(HexId(nonce) && p.runNonce==nonce,"Capture permit run nonce differs from explicit environment.");
		p.id=Number(row,"permitId"); auto& s=p.scope;
		s.project=Number(row,"project"); s.play=Number(row,"play",true); s.renderer=Number(row,"renderer"); s.backend=Number(row,"backend"); s.scene=Number(row,"scene");
		s.cameraId=row.at("cameraId").get<std::string>(); Need(HexId(s.cameraId),"Exact nonempty camera ID required.");
		s.objectGeneration=Number(row,"objectGeneration"); s.componentGeneration=Number(row,"componentGeneration"); s.bindingGeneration=Number(row,"bindingGeneration");
		const auto viewType=Number(row,"viewType",true), outputKind=Number(row,"outputKind",true), outputId=Number(row,"outputId");
		Need(viewType==0 && (outputKind==0 || outputKind==2) && outputId<=UINT32_MAX,"Only exact normal Game/Runtime views are eligible.");
		s.viewType=std::uint32_t(viewType); s.outputKind=std::uint32_t(outputKind); s.outputId=std::uint32_t(outputId);
		s.viewLifetime=Number(row,"viewLifetime"); s.referenceViewId=Number(row,"referenceViewId"); s.waterEpoch=Number(row,"waterEpoch");
		p.minimumFrame=Number(row,"minimumFrame"); p.maximumFrame=Number(row,"maximumFrame");
		p.minimumTick=Number(row,"minimumWaterTick",true); p.maximumTick=Number(row,"maximumWaterTick",true);
		Need(p.maximumFrame>=p.minimumFrame && p.maximumFrame-p.minimumFrame<=4096 && p.maximumTick>=p.minimumTick && p.maximumTick-p.minimumTick<=4096,"Capture permit frame/tick window is invalid or unbounded.");
		const auto count=Number(row,"captureCount"); Need(count<=16,"Capture permit exceeds sixteen recordings."); p.captureCount=std::uint32_t(count);
		if(row.contains("currentWakeSourceId")) { p.currentWakeSourceId=row.at("currentWakeSourceId").get<std::string>(); Need(HexId(p.currentWakeSourceId),"Invalid current wake source ID."); }
		return p;
	}
	inline bool Matches(const Permit& p, const Candidate& c) noexcept
	{
		const auto& s=p.scope;
		return s.project==c.project && s.play==c.play && s.renderer==c.renderer && s.backend==c.backend && s.scene==c.scene
			&& s.cameraId==c.cameraId && s.objectGeneration==c.objectGeneration && s.componentGeneration==c.componentGeneration && s.bindingGeneration==c.bindingGeneration
			&& s.viewType==c.viewType && s.outputKind==c.outputKind && s.outputId==c.outputId && s.viewLifetime==c.viewLifetime && s.referenceViewId==c.referenceViewId
			&& s.waterEpoch==c.waterEpoch && c.frame>=p.minimumFrame && c.frame<=p.maximumFrame && c.waterTick>=p.minimumTick && c.waterTick<=p.maximumTick
			&& (p.currentWakeSourceId.empty() || std::find(c.currentWakeSources.begin(),c.currentWakeSources.end(),p.currentWakeSourceId)!=c.currentWakeSources.end());
	}
	struct Selection { std::shared_ptr<const Permit> permit; Candidate candidate; std::uint32_t ordinal=0; };
	// Pure admission ledger: recording/discard never consumes an ordinal. Only
	// a successful queue-submit callback accepts a selected command once.
	class Ledger
	{
	public:
		void Set(std::shared_ptr<const Permit> next)
		{
			Need(next && (!active || next->id>=active->id),"Capture permit ID moved backwards.");
			if(active && next->id==active->id) { Need(next->rawBytes==active->rawBytes,"Capture permit ID was reused with changed bytes."); return; }
			active=std::move(next); accepted=0;
		}
		std::optional<Selection> Select(const Candidate& c) const
		{
			if(!active || accepted>=active->captureCount || totalAccepted>=64 || c.frame<=lastAcceptedFrame || !Matches(*active,c)) return {};
			return Selection{active,c,accepted};
		}
		bool Accept(const Selection& s) noexcept
		{
			if(s.permit!=active || s.ordinal!=accepted || accepted>=active->captureCount || totalAccepted>=64 || s.candidate.frame<=lastAcceptedFrame || !Matches(*active,s.candidate)) return false;
			++accepted; ++totalAccepted; lastAcceptedFrame=s.candidate.frame; return true;
		}
	private:
		std::shared_ptr<const Permit> active;
		std::uint32_t accepted=0, totalAccepted=0;
		std::uint64_t lastAcceptedFrame=0;
	};
	inline bool PlainPath(const std::filesystem::path& path)
	{
		for(auto current=path;!current.empty();current=current.parent_path())
		{
			std::error_code error; const auto status=std::filesystem::symlink_status(current,error);
			if(error || !std::filesystem::exists(status) || std::filesystem::is_symlink(status)) return false;
#ifdef _WIN32
			const auto attributes=GetFileAttributesW(current.c_str());
			if(attributes==INVALID_FILE_ATTRIBUTES || (attributes&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#endif
			if(current==current.parent_path()) break;
		}
		return true;
	}
	class Reader
	{
	public:
		static std::unique_ptr<Reader> Open(const std::filesystem::path& outputRoot, std::string& reason)
		{
			const auto* file=std::getenv("TERRAENGINE_WATER_CAPTURE_PERMIT"); if(!file || !*file) return {};
			try {
				const auto* nonce=std::getenv("TERRAENGINE_WATER_CAPTURE_RUN_NONCE"); Need(nonce && HexId(nonce),"Capture permit needs explicit nonzero run nonce.");
				const std::filesystem::path path(file);
				Need(path.is_absolute() && outputRoot.is_absolute() && PlainPath(outputRoot),"Capture permit needs a plain absolute owned output root.");
				Need(path.lexically_normal()==path && path.parent_path()==outputRoot.lexically_normal() && path.filename()=="water-capture-permit.json","Capture permit must be the fixed file immediately beneath Water output root.");
				auto result=std::make_unique<Reader>(); result->path=path; result->nonce=nonce; return result;
			} catch(const std::exception& e) { reason=e.what(); return {}; }
		}
		std::optional<Selection> Select(const Candidate& candidate, std::string& reason)
		{
			const auto now=std::chrono::steady_clock::now();
			if(now>=nextPoll)
			{
				nextPoll=now+std::chrono::milliseconds(50); valid=false;
				try {
					if(!std::filesystem::exists(path)) return {};
					Need(PlainPath(path),"Capture permit path contains a reparse/symlink owner.");
					const auto bytes=ReadGraphicsFixtureFile(path,16384); Need(bool(bytes),"Capture permit could not be read atomically within its bound.");
					ledger.Set(std::make_shared<const Permit>(Parse(*bytes,nonce))); valid=true;
				} catch(const std::exception& e) { reason=e.what(); }
			}
			return valid ? ledger.Select(candidate) : std::nullopt;
		}
		bool Accept(const Selection& selection) noexcept { return ledger.Accept(selection); }
	private:
		std::filesystem::path path; std::string nonce; Ledger ledger; bool valid=false;
		std::chrono::steady_clock::time_point nextPoll{};
	};
	inline nlohmann::json Scope(const Candidate& c)
	{
		return {{"project",std::to_string(c.project)},{"play",std::to_string(c.play)},{"renderer",std::to_string(c.renderer)},{"backend",std::to_string(c.backend)},
			{"scene",std::to_string(c.scene)},{"cameraId",c.cameraId},{"objectGeneration",std::to_string(c.objectGeneration)},{"componentGeneration",std::to_string(c.componentGeneration)},{"bindingGeneration",std::to_string(c.bindingGeneration)},
			{"viewType",std::to_string(c.viewType)},{"outputKind",std::to_string(c.outputKind)},{"outputId",std::to_string(c.outputId)},{"viewLifetime",std::to_string(c.viewLifetime)},{"referenceViewId",std::to_string(c.referenceViewId)},
			{"frame",std::to_string(c.frame)},{"settingsRevision",std::to_string(c.settingsRevision)},{"waterEpoch",std::to_string(c.waterEpoch)},{"waterTick",std::to_string(c.waterTick)},{"waterRevision",std::to_string(c.waterRevision)}};
	}
}
