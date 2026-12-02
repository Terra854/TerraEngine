#include "WaterWaveAuthoringControls.h"
#include <imgui.h>
#include <cmath>
namespace TerraEngine::Editor::WaterAuthoring
{
	namespace
	{
		bool Band(const char* label,std::vector<Water::WaveSource>& rows,Water::WaveBand band,std::size_t total){
			bool changed=false;ImGui::PushID(label);
			if(ImGui::TreeNode(label)){
				std::optional<std::size_t> remove;
				for(std::size_t i=0;i<rows.size();++i){ImGui::PushID(static_cast<int>(i));auto& row=rows[i];if(ImGui::TreeNode("Source","Component %u",static_cast<unsigned>(i))){
					changed|=ImGui::InputDouble("Angular frequency (rad/s)",&row.angularFrequency,.05,.5,"%.4f");changed|=ImGui::InputDouble("Source amplitude (m)",&row.amplitudeMetres,.01,.1,"%.4f");
					double angle=std::atan2(row.direction.y,row.direction.x)*180.0/3.14159265358979323846;
					if(ImGui::InputDouble("Direction (degrees, local XZ)",&angle,1,15,"%.2f")){const double radians=angle*3.14159265358979323846/180.0;row.direction={std::cos(radians),std::sin(radians)};changed=true;}
					changed|=ImGui::InputDouble("Phase (radians)",&row.phaseRadians,.05,.5,"%.4f");if(ImGui::SmallButton("Remove component"))remove=i;ImGui::TreePop();}ImGui::PopID();}
				if(remove){rows.erase(rows.begin()+*remove);changed=true;}
				ImGui::BeginDisabled(total>=Water::kMaximumAmbientWaveComponents);
				if(ImGui::Button("Add component")){rows.push_back({band,band==Water::WaveBand::Swell?.75:2.4,band==Water::WaveBand::Swell?.18:.035,{1,0},0});changed=true;}ImGui::EndDisabled();ImGui::TreePop();
			}ImGui::PopID();return changed;
		}
	}
	bool DrawWaterWaveAuthoringControls(WaterBodyComponent& body){
		if(!ImGui::CollapsingHeader("Ambient waves and mean current",ImGuiTreeNodeFlags_DefaultOpen))return false;
		auto& waves=body.waves;bool changed=false;bool noMeanCurrent=!waves.meanCurrentEnabled;
		if(ImGui::Checkbox("No mean current",&noMeanCurrent)){waves.meanCurrentEnabled=!noMeanCurrent;changed=true;}
		ImGui::TextWrapped("Mean flow is separate from wave phase and local vertical motion. River downstream flow remains authored by its path.");
		const bool pool=body.preset==Water::WaterPreset::Pool;ImGui::BeginDisabled(pool);
		if(ImGui::Button("Calm")){waves.still=true;changed=true;}
		ImGui::SameLine();if(ImGui::Button("Wind ripples")){const auto seed=Water::MakeDefaultWaterAuthoredWaves(Water::WaterPreset::Ocean);if(waves.wind.empty())waves.wind=seed.wind;waves.still=false;waves.windEnabled=true;waves.swellEnabled=false;changed=true;}
		ImGui::SameLine();if(ImGui::Button("Swell and wind")){const auto seed=Water::MakeDefaultWaterAuthoredWaves(Water::WaterPreset::Ocean);if(waves.swell.empty())waves.swell=seed.swell;if(waves.wind.empty())waves.wind=seed.wind;waves.still=false;waves.swellEnabled=true;waves.windEnabled=true;changed=true;}
		changed|=ImGui::Checkbox("Calm ambient surface",&waves.still);changed|=ImGui::Checkbox("Enable swell band",&waves.swellEnabled);changed|=ImGui::Checkbox("Enable wind band",&waves.windEnabled);
		ImGui::TextWrapped("Calm suppresses both ambient bands and retains their settings. Explicit local ripples remain separate.");
		changed|=ImGui::InputDouble("Offshore reference depth (m)",&waves.referenceDepthMetres,.5,5,"%.3f");
		if(ImGui::TreeNode("Wave transformation limits")){changed|=ImGui::InputDouble("Maximum steepness (ka)",&waves.limits.maximumSteepness,.01,.1,"%.4f");changed|=ImGui::InputDouble("Maximum height/depth (H/h)",&waves.limits.maximumHeightDepthRatio,.01,.1,"%.4f");changed|=ImGui::InputDouble("Maximum shoaling gain",&waves.limits.maximumShoalingGain,.1,1,"%.3f");ImGui::TreePop();}
		changed|=Band("Swell components",waves.swell,Water::WaveBand::Swell,waves.swell.size()+waves.wind.size());changed|=Band("Wind components",waves.wind,Water::WaveBand::Wind,waves.swell.size()+waves.wind.size());ImGui::EndDisabled();
		if(pool)ImGui::TextWrapped("Pool ambient waves stay exactly still. Preview ripple controls produce separate, explicit local impacts.");
		return changed;
	}
}
