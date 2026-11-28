#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <vector>

namespace TerraEngine::TestSupport::GameViewRateWitness
{
	// One private set2/binding0 STORAGE_BUFFER. CPU uploads immutable header and
	// bit mask; GPU fills only the counter region. No shader push ABI is added.
	inline constexpr std::uint32_t kMagic = 0x56525357u, kVersion = 1u;
	inline constexpr std::uint32_t kValidRateMask = (1u<<0u)|(1u<<1u)|(1u<<2u)|(1u<<4u)|(1u<<5u)|(1u<<6u)|(1u<<8u)|(1u<<9u)|(1u<<10u);
	struct alignas(16) Header
	{
		std::uint32_t magic = kMagic, version = kVersion, rasterWidth = 0, rasterHeight = 0;
		std::uint32_t maskWordCount = 0, expectedIdentityIndex = 0, expectedStatsSlot = 0, allowedRateMask = 0;
		std::uint32_t maskOffsetBytes = 80u, countersOffsetBytes = 0, bufferBytes = 0, reserved0 = 0;
		std::uint32_t requestNonceLow = 0, requestNonceHigh = 0, frameIdLow = 0, frameIdHigh = 0;
		std::uint32_t rasterSamples = 1, reserved1 = 0, reserved2 = 0, reserved3 = 0;
	};
	struct alignas(16) Counters
	{
		std::uint32_t eligibleInvocations = 0, coarseInvocations = 0, invalidRateInvocations = 0, reserved = 0;
		std::array<std::uint32_t,16> rateInvocations{};
	};
	static_assert(sizeof(Header)==80u && offsetof(Header,maskWordCount)==16u && offsetof(Header,maskOffsetBytes)==32u
		&& offsetof(Header,requestNonceLow)==48u && offsetof(Header,rasterSamples)==64u);
	static_assert(sizeof(Counters)==80u && offsetof(Counters,rateInvocations)==16u);
	// Bit y*width+x is eligible. Trailing mask bits must remain zero. Callers
	// derive this mask from frozen geometry/reference edges before VRS results.
	inline std::optional<Header> MakeLayout(std::uint32_t width,std::uint32_t height) noexcept
	{
		const auto pixels=std::uint64_t(width)*height;
		if(!pixels || pixels>std::numeric_limits<std::uint32_t>::max())return {};
		const auto words=(pixels+31u)/32u, counters=(sizeof(Header)+words*4u+15u)&~std::uint64_t(15u);
		if(counters+sizeof(Counters)>std::numeric_limits<std::uint32_t>::max())return {};
		Header header;header.rasterWidth=width;header.rasterHeight=height;header.maskWordCount=static_cast<std::uint32_t>(words);
		header.countersOffsetBytes=static_cast<std::uint32_t>(counters);header.bufferBytes=static_cast<std::uint32_t>(counters+sizeof(Counters));return header;
	}
	inline constexpr std::uint32_t kMaximumFragmentRadius = 3u;
	// Without assuming which corner Vulkan reports in FragCoord, a 4x4
	// fragment can extend three raster pixels in any direction. Precompute
	// valid centers from the independent mask, including any internal holes.
	inline std::vector<std::uint32_t> EligibleFragmentCenters(std::span<const std::uint32_t> source,
		std::uint32_t width, std::uint32_t height)
	{
		constexpr auto radius = kMaximumFragmentRadius;
		const auto layout = MakeLayout(width, height);
		if (!layout || source.size() != layout->maskWordCount || width <= 2u * radius || height <= 2u * radius) return {};
		std::vector<std::uint32_t> centers(source.size());
		const auto contains = [&](std::uint32_t x, std::uint32_t y) {
			const auto address = std::size_t(y) * width + x;
			return (source[address / 32u] & (1u << (address % 32u))) != 0;
		};
		for (auto y = radius; y < height - radius; ++y)
			for (auto x = radius; x < width - radius; ++x)
			{
				if (!contains(x, y)) continue;
				bool eligible = true;
				for (auto nearbyY = y - radius; eligible && nearbyY <= y + radius; ++nearbyY)
					for (auto nearbyX = x - radius; nearbyX <= x + radius; ++nearbyX)
						if (!contains(nearbyX, nearbyY)) { eligible = false; break; }
				if (eligible)
				{
					const auto address = std::size_t(y) * width + x;
					centers[address / 32u] |= 1u << (address % 32u);
				}
			}
		return centers;
	}
	enum class HistogramValidation { ConsistentFine, ConsistentCoarse, Malformed, NoEligible, IllegalRate, InconsistentCounts };
	// Pure shape/count validation, NEVER GPU completion proof. Parent must join
	// this byte payload to its actual accepted command/fence/view/frame first.
	inline HistogramValidation ValidateHistogram(const Header& h,const Counters& c) noexcept
	{
		const auto layout=MakeLayout(h.rasterWidth,h.rasterHeight);
		if(!layout || h.magic!=kMagic || h.version!=kVersion || h.maskWordCount!=layout->maskWordCount
			|| h.maskOffsetBytes!=layout->maskOffsetBytes || h.countersOffsetBytes!=layout->countersOffsetBytes || h.bufferBytes!=layout->bufferBytes
			|| !h.expectedIdentityIndex || !(h.allowedRateMask&1u) || (h.allowedRateMask&~kValidRateMask)
			|| !((h.requestNonceLow|h.requestNonceHigh)&&(h.frameIdLow|h.frameIdHigh)) || (h.rasterSamples!=1u && h.rasterSamples!=4u)
			|| h.reserved0 || h.reserved1 || h.reserved2 || h.reserved3 || c.reserved)return HistogramValidation::Malformed;
		if(!c.eligibleInvocations)return HistogramValidation::NoEligible;
		if(c.invalidRateInvocations)return HistogramValidation::IllegalRate;
		std::uint64_t total=0,coarse=0;
		for(std::uint32_t code=0;code<c.rateInvocations.size();++code){
			if(c.rateInvocations[code] && !(h.allowedRateMask&(1u<<code)))return HistogramValidation::IllegalRate;
			total+=c.rateInvocations[code];if(code)coarse+=c.rateInvocations[code];
		}
		if(total!=c.eligibleInvocations || coarse!=c.coarseInvocations)return HistogramValidation::InconsistentCounts;
		return coarse?HistogramValidation::ConsistentCoarse:HistogramValidation::ConsistentFine;
	}
}
