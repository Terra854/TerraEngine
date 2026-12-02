// Standalone CPU/file contract probe. These synthetic candidates exercise
// admission guards; they do not claim an actual Vulkan submit or GPU capture.
#include "Tests/Support/Water/WaterCapturePermit.h"
#include <iostream>

using namespace TerraEngine::TestSupport::WaterCapture;
namespace
{
	int checks=0;
	void Check(bool value,const char* why) { ++checks; if(!value) throw std::runtime_error(why); }
	template<class F> void Reject(F&& f) { bool rejected=false; try { f(); } catch(...) { rejected=true; } Check(rejected,"Malformed permit was accepted."); }
	nlohmann::json Request()
	{
		return {{"schemaVersion",1},{"fixtureId","water-frame-capture-permit-v1"},{"runNonce",std::string(32,'a')},{"permitId","1"},
			{"project","1"},{"play","2"},{"renderer","3"},{"backend","4"},{"scene","5"},{"cameraId",std::string(32,'b')},
			{"objectGeneration","6"},{"componentGeneration","7"},{"bindingGeneration","8"},{"viewType","0"},{"outputKind","2"},{"outputId","2"},
			{"viewLifetime","9"},{"referenceViewId","10"},{"waterEpoch","11"},{"minimumWaterTick","20"},{"maximumWaterTick","40"},
			{"minimumFrame","100"},{"maximumFrame","120"},{"captureCount","3"},{"currentWakeSourceId",std::string(32,'c')}};
	}
}
int main()
{
	try
	{
		const auto request=Request(); const auto nonce=std::string(32,'a'); const auto permit=std::make_shared<const Permit>(Parse(request.dump(),nonce));
		Candidate candidate=permit->scope; candidate.frame=100; candidate.waterTick=20; candidate.waterRevision=15; candidate.currentWakeSources.push_back(std::string(32,'c'));
		Check(Matches(*permit,candidate),"Exact candidate did not match.");
		for(const auto key:{"project","play","renderer","backend","scene","objectGeneration","componentGeneration","bindingGeneration","viewLifetime","referenceViewId","waterEpoch"})
		{
			auto altered=request; altered[key]="999"; Check(!Matches(Parse(altered.dump(),nonce),candidate),"Wrong physical lifetime matched.");
		}
		for(const auto key:{"cameraId","currentWakeSourceId"}) { auto altered=request; altered[key]=std::string(32,'d'); Check(!Matches(Parse(altered.dump(),nonce),candidate),"Wrong camera/wake source matched."); }
		for(const auto key:{"outputKind","outputId"}) { auto altered=request; altered[key]=key==std::string("outputKind")?"0":"4"; Check(!Matches(Parse(altered.dump(),nonce),candidate),"Wrong normal output matched."); }
		for(const auto key:{"maximumFrame","maximumWaterTick"}) { auto altered=request; altered[key]="0"; Reject([&]{Parse(altered.dump(),nonce);}); }
		for(const auto key:{"minimumFrame","maximumFrame","minimumWaterTick","maximumWaterTick"}) { auto altered=request; altered[key]="9999999999999999999"; Reject([&]{Parse(altered.dump(),nonce);}); }
		for(const auto key:{"captureCount","viewType","outputKind"}) { auto altered=request; altered[key]="99"; Reject([&]{Parse(altered.dump(),nonce);}); }
		{ auto altered=request; altered["renderer"]=3; Reject([&]{Parse(altered.dump(),nonce);}); }
		{ auto altered=request; altered["renderer"]="03"; Reject([&]{Parse(altered.dump(),nonce);}); }
		{ auto altered=request; altered["unknown"]=true; Reject([&]{Parse(altered.dump(),nonce);}); }
		Reject([&]{Parse(request.dump(),std::string(32,'d'));});
		Reject([&]{Parse("{\"permitId\":\"1\",\"permitId\":\"2\"}",nonce);});
		Reject([&]{Parse(std::string(16385,' '),nonce);});
		Ledger ledger; ledger.Set(permit);
		const auto abandoned=ledger.Select(candidate); Check(bool(abandoned) && abandoned->ordinal==0,"First record ordinal differs.");
		const auto retry=ledger.Select(candidate); Check(bool(retry) && retry->ordinal==0,"Recording consumed a permit.");
		Check(ledger.Accept(*retry),"Actual callback simulation failed."); Check(!ledger.Accept(*abandoned),"Duplicate acceptance consumed ordinal.");
		Check(!ledger.Select(candidate),"Same frame reused a permit."); ++candidate.frame;
		auto second=ledger.Select(candidate); Check(second && second->ordinal==1,"Second accepted ordinal differs.");
		Check(ledger.Accept(*second),"Second acceptance failed."); ++candidate.frame;
		auto third=ledger.Select(candidate); Check(third && ledger.Accept(*third),"Third acceptance failed."); ++candidate.frame;
		Check(!ledger.Select(candidate),"Permit exceeded requested count.");
		{ auto changed=request; changed["captureCount"]="4"; Reject([&]{ledger.Set(std::make_shared<const Permit>(Parse(changed.dump(),nonce)));}); }
		{ auto next=request; next["permitId"]="2"; ledger.Set(std::make_shared<const Permit>(Parse(next.dump(),nonce))); Check(bool(ledger.Select(candidate)),"New permit did not arm."); Reject([&]{ledger.Set(permit);}); }
		candidate.frame=121; Check(!ledger.Select(candidate),"Expired frame window matched."); candidate.frame=103; candidate.waterTick=41; Check(!ledger.Select(candidate),"Expired Water tick matched.");
		// A normal file read exercises the real Windows sharing/path guard. No
		// process other than this standalone probe receives the environment.
#ifdef _WIN32
		const auto root=std::filesystem::temp_directory_path()/("WaterCapturePermitChecks-"+std::to_string(GetCurrentProcessId()));
		Check(std::filesystem::create_directory(root),"Fresh CPU contract directory unavailable.");
		const auto path=root/"water-capture-permit.json";
		struct Cleanup {std::filesystem::path file,root;~Cleanup(){std::error_code e;std::filesystem::remove(file,e);std::filesystem::remove(root,e);}} cleanup{path,root};
		{std::ofstream file(path,std::ios::binary); file<<request.dump();}
		_putenv_s("TERRAENGINE_WATER_CAPTURE_PERMIT",path.string().c_str()); _putenv_s("TERRAENGINE_WATER_CAPTURE_RUN_NONCE",nonce.c_str());
		std::string reason; auto reader=Reader::Open(root,reason); Check(bool(reader),"Exact owned permit path rejected."); candidate.waterTick=20;
		Check(bool(reader->Select(candidate,reason)),"Actual bounded file could not select synthetic candidate.");
		_putenv_s("TERRAENGINE_WATER_CAPTURE_PERMIT",(root/"other.json").string().c_str()); Check(!Reader::Open(root,reason),"Arbitrary permit filename accepted.");
#endif
		std::cout<<"PASS "<<checks<<" CPU/file permit checks; no native execution\n"; return 0;
	}
	catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
