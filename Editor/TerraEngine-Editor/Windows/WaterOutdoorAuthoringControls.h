// Detached outdoor Water authoring. These helpers never mutate live components.
#pragma once
#include "WaterAuthoringControls.h"
namespace TerraEngine::Editor::WaterAuthoring
{
	const char* PresetLabel(Water::WaterPreset) noexcept;
	std::optional<WaterBodyComponent> MakeOutdoorDefaults(Water::WaterPreset,std::string& reason);
	std::optional<Creation> BuildOutdoorCreation(const CreateContext&,Water::WaterPreset,std::string transactionId,std::string& reason);
	std::optional<Edit> BuildOutdoorEdit(const Snapshot&,const WaterBodyComponent&,std::string transactionId,std::string label,std::string& reason);
	// Mutates only the caller's bounded draft. Intermediate invalid outlines stay
	// editable; the caller validates the whole candidate before one Apply.
	bool DrawOutdoorFields(WaterBodyComponent&);
	// Reads retained publication/registered metadata only; it never loads assets
	// or treats an authored request as native or GPU acceptance.
	void DrawWaterAuthoringDiagnostics(const Snapshot&,const WaterBodyComponent&);
}
