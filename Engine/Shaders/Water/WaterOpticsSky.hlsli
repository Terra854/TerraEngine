// Exact procedural/sun equations copied from the current engine SkyBackground.
// Source SHA256 8f3f97ca5c73542f6c5fec8442fece53e53b1a60250867e3c0e9c6f604c64d5e; only names and captured-parameter plumbing differ.
#ifndef TERRA_WATER_OPTICS_SKY
#define TERRA_WATER_OPTICS_SKY
static const float kSunFullyHiddenHeight = -0.18f;
static const float kSunDiskVisibleHeight = 0.0f;
static const float kSunTwilightStartHeight = -0.16f;
static const float kSunDaylightHeight = 0.22f;
struct OpticalSkySettings {float4 horizonTintIntensity,zenithTintExposure,groundTintPadding,sunDirection;};
float OpticalSkyGetSunVisibility(float sunHeight)
{
	// Keep the solar disk and its bloom alive until the light has actually
	// slipped beneath the horizon instead of disappearing too early.
	return smoothstep(kSunFullyHiddenHeight, kSunDiskVisibleHeight, sunHeight);
}

float OpticalSkyGetSunTwilight(float sunHeight)
{
	// Keep twilight confined to a narrow band near the horizon so the sky does
	// not stay lit through the whole under-horizon half rotation.
	float dawnRamp = smoothstep(kSunTwilightStartHeight, 0.015f, sunHeight);
	float daylightFade = 1.0f - smoothstep(0.08f, 0.30f, sunHeight);
	return saturate(dawnRamp * daylightFade);
}

float OpticalSkyGetSunDaylight(float sunHeight)
{
	return smoothstep(kSunFullyHiddenHeight, kSunDaylightHeight, sunHeight);
}

float OpticalSkyGetSkyVisibility(float sunHeight)
{
	// Fade the entire sky over the last part of sunset so textured skies do not
	// snap to black the moment the threshold is crossed.
	return smoothstep(kSunFullyHiddenHeight, 0.02f, sunHeight);
}

float OpticalSkyGetSunDiscVisibility(float sunHeight)
{
	// The solar disc itself should never render below the horizon, even while
	// the surrounding sky is still easing through twilight.
	return smoothstep(0.0f, 0.02f, sunHeight);
}

float OpticalSkyGetHorizonFacing(float3 worldDirection, float3 sunDirection)
{
	// Project both directions onto the horizon so dawn light is strongest on the
	// actual sun side instead of wrapping evenly around the whole sky.
	float2 horizonWorld = worldDirection.xz;
	float2 horizonSun = sunDirection.xz;
	float horizonWorldLengthSquared = max(dot(horizonWorld, horizonWorld), 0.0001f);
	float horizonSunLengthSquared = max(dot(horizonSun, horizonSun), 0.0001f);
	float2 horizonWorldDirection = horizonWorld * rsqrt(horizonWorldLengthSquared);
	float2 horizonSunDirection = horizonSun * rsqrt(horizonSunLengthSquared);
	return saturate(dot(horizonWorldDirection, horizonSunDirection) * 0.5f + 0.5f);
}

float3 OpticalSkyBuildFallbackGradient(float3 worldDirection, float3 sunDirection, OpticalSkySettings settings)
{
	float sunHeight = clamp(sunDirection.y, -1.0f, 1.0f);
	float daylight = OpticalSkyGetSunDaylight(sunHeight);
	float twilight = OpticalSkyGetSunTwilight(sunHeight);
	float lowSun = 1.0f - smoothstep(0.03f, 0.28f, sunHeight);
	float upwardBlend = smoothstep(-0.08f, 0.85f, worldDirection.y);
	float belowHorizonBlend = smoothstep(0.0f, 0.7f, saturate(-worldDirection.y));
	float horizonBand = exp(-abs(worldDirection.y) * 18.0f);
	float sunFacing = saturate(dot(worldDirection, sunDirection));
	float horizonFacing = OpticalSkyGetHorizonFacing(worldDirection, sunDirection);
	float horizonFocus = pow(horizonFacing, 5.0f);
	float horizonSunLock = exp(-abs(sunHeight) * 11.0f);
	float forwardScatter = pow(sunFacing, lerp(7.0f, 3.2f, lowSun));

	float3 dayHorizon = settings.horizonTintIntensity.rgb;
	float3 dayZenith = settings.zenithTintExposure.rgb;
	float3 dayGround = settings.groundTintPadding.rgb;
	float3 nightHorizon = float3(0.0f, 0.0f, 0.0f);
	float3 nightZenith = float3(0.0f, 0.0f, 0.0f);
	float3 nightGround = float3(0.0f, 0.0f, 0.0f);

	float3 horizonColor = lerp(nightHorizon, dayHorizon, daylight);
	float3 zenithColor = lerp(nightZenith, dayZenith, daylight);
	float3 groundColor = lerp(nightGround, dayGround, daylight);

	float3 skyGradient = lerp(horizonColor, zenithColor, upwardBlend);
	float3 baseGradient = lerp(skyGradient, groundColor, belowHorizonBlend);

	// Keep only a faint global haze and concentrate the warm dawn band around
	// the sun-facing azimuth so the horizon does not glow in every direction.
	float3 twilightBandColor = lerp(float3(0.34f, 0.09f, 0.03f), float3(1.00f, 0.46f, 0.12f), horizonSunLock);
	float3 ambientTwilight = twilightBandColor * horizonBand * twilight * 0.08f;
	float3 twilightBand = twilightBandColor * horizonBand * twilight * (0.12f + 1.15f * horizonFocus);

	// Forward scattering adds the taller, softer sunrise column around the sun.
	float3 sunriseScatterColor = lerp(float3(0.95f, 0.42f, 0.14f), float3(1.00f, 0.78f, 0.45f), daylight);
	float sunriseScatter = forwardScatter * horizonBand * (0.15f + 1.45f * twilight + 0.40f * lowSun);

	return baseGradient + ambientTwilight + twilightBand + sunriseScatterColor * sunriseScatter;
}

float3 OpticalSkyBuildSunContribution(float3 direction, OpticalSkySettings settings)
{
	float3 sunDirection = normalize(settings.sunDirection.xyz);
	float sunHeight = clamp(sunDirection.y, -1.0f, 1.0f);
	float sunVisibility = OpticalSkyGetSunDiscVisibility(sunHeight);
	if (sunVisibility <= 0.0001f)
	{
		return float3(0.0f, 0.0f, 0.0f);
	}

	float daylight = OpticalSkyGetSunDaylight(sunHeight);
	float lowSun = 1.0f - smoothstep(0.03f, 0.28f, sunHeight);
	float sunAlignment = saturate(dot(direction, sunDirection));
	float verticalBloomMask = exp(-abs(direction.y - sunDirection.y) * lerp(6.5f, 11.0f, daylight));
	float sunDisk = smoothstep(0.99950f, 0.99988f, sunAlignment);
	float innerGlow = pow(sunAlignment, lerp(180.0f, 320.0f, daylight));
	float outerGlow = pow(sunAlignment, lerp(18.0f, 30.0f, daylight)) * verticalBloomMask;

	float3 diskColor = lerp(float3(1.00f, 0.82f, 0.52f), float3(1.00f, 0.96f, 0.90f), daylight);
	float3 glowColor = lerp(float3(1.00f, 0.58f, 0.20f), float3(1.00f, 0.88f, 0.62f), daylight);
	float diskIntensity = lerp(2.0f, 4.5f, daylight);
	float innerGlowIntensity = lerp(1.8f, 0.9f, daylight);
	float outerGlowIntensity = lerp(1.2f, 0.18f, daylight) + lowSun * 0.45f;

	return sunVisibility * (
		diskColor * (sunDisk * diskIntensity) +
		glowColor * (innerGlow * innerGlowIntensity + outerGlow * outerGlowIntensity));
}


#endif
