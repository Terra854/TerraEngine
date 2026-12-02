#include "WaterQualityControls.h"
#include <imgui.h>
namespace TerraEngine::Editor::WaterAuthoring
{
	bool DrawWaterQualityFields(Water::WaterQualitySettings& value)
	{
		bool changed=false;
		if(!ImGui::TreeNode("Water cost controls"))return false;
		ImGui::TextWrapped("Cost controls retain authored appearance strengths. Triangle budgets reject preparation when exact geometry does not fit; they do not simplify wet boundaries.");
		changed|=ImGui::InputScalar("Wave triangle budget",ImGuiDataType_U32,&value.waveTriangleBudget);
		changed|=ImGui::InputScalar("Local disturbance triangle budget",ImGuiDataType_U32,&value.localDisturbanceTriangleBudget);
		changed|=ImGui::Checkbox("Reflection work",&value.reflectionEnabled);
		// Keep the serialized foam value for existing scenes without exposing an inactive control.
		changed|=ImGui::Checkbox("Caustics work",&value.causticsEnabled);
		ImGui::TextWrapped("Local disturbance enable and surface displacement remain the existing controls. These values are authored requests; a native accepted publication establishes whether the requested work is active.");
		if(!Water::ValidateWaterQuality(value))ImGui::TextWrapped("Budgets must be positive. Wave maximum: %u; local disturbance maximum: %u.",Water::kMaximumWaterQualityWaveTriangles,Water::kMaximumWaterQualityDisturbanceTriangles);
		ImGui::TreePop();return changed;
	}
}
