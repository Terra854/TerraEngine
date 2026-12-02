#include "Water/WaterPresets.h"
namespace TerraEngine::Water
{
	WaterPoolPresetDefaults MakeWaterPoolDefaults(WaterPoolReferenceSize size)
	{
		WaterPoolPresetDefaults result;
		result.boundary.poolSizeMetres = size == WaterPoolReferenceSize::Swimming ? glm::dvec2{25.0,10.0} : glm::dvec2{2.0,3.0};
		return result; // Stillness does not disable future optics or local response.
	}
}
