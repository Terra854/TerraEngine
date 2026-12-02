#pragma once
#include "Components/WaterBodyComponent.h"
namespace TerraEngine::Editor::WaterAuthoring
{
	// Changes a copied authored candidate only. Caller owns Apply/Cancel and
	// the existing exact-precondition transaction/terminal receipt workflow.
	bool DrawWaterWaveAuthoringControls(WaterBodyComponent&);
}
