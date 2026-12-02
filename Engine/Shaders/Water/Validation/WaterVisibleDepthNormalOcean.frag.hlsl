// Testing-only Ocean MRT wrapper. Compile the exact actual optical family:
// rectangle union includes every retained dry exclusion; no finite substitute.
#define TERRAENGINE_WATER_OCEAN_SHAPES 1
#ifndef TERRAENGINE_WATER_OCEAN_RECTANGLES
#define TERRAENGINE_WATER_OCEAN_RECTANGLES 0
#endif
#include "WaterVisibleDepthNormal.frag.hlsl"
