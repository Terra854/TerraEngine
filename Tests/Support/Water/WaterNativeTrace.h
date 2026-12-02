// Opt-in Testing observer. The renderer supplies actual queue and resource
// events. Each line is a single JSON object for the installed fixture runner.
#pragma once

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <string_view>
#include <nlohmann/json.hpp>

namespace TerraEngine::TestSupport::WaterNativeTrace
{
	inline bool Enabled() noexcept
	{
		static const bool enabled = [] {
			const auto* setting = std::getenv("TERRAENGINE_WATER_NATIVE_ACCEPTANCE");
			return setting && std::string_view(setting) == "1";
		}();
		return enabled;
	}

	inline const char* OutputRoot() noexcept
	{
		const auto* path = Enabled() ? std::getenv("TERRAENGINE_WATER_OUTPUT_ROOT") : nullptr;
		return path && *path ? path : nullptr;
	}

	inline std::array<char, 33> EncodeUuid(const std::uint8_t* uuid) noexcept
	{
		std::array<char, 33> encoded{};
		constexpr char digits[] = "0123456789abcdef";
		for (std::size_t index = 0; index < 16; ++index)
		{
			encoded[index * 2] = digits[uuid[index] >> 4];
			encoded[index * 2 + 1] = digits[uuid[index] & 15];
		}
		return encoded;
	}

	// Collectors may miss data on output failure. Keep the production queue
	// boundary independent of Testing IO, and never turn that gap into success.
	template<class BuildRow>
	void Observe(const char* kind, BuildRow&& buildRow) noexcept
	{
		if (!Enabled()) return;
		try
		{
			auto row = buildRow();
			row["kind"] = kind;
			row["schemaVersion"] = 1;
			const auto line = row.dump();
			std::fprintf(stderr, "WATER_NATIVE %s\n", line.c_str());
		}
		catch (...)
		{
			std::fputs("WATER_NATIVE evidence unavailable\n", stderr);
		}
	}
}
