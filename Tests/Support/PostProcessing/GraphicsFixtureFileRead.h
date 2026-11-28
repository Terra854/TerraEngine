#pragma once

#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <string>
#ifdef _WIN32
#include <Windows.h>
#endif

namespace TerraEngine::TestSupport
{
	// Managed fixtures replace checkpoints atomically. Readers must hold a
	// handle to one immutable generation without blocking the next rename.
	inline std::optional<std::string> ReadGraphicsFixtureFile(const std::filesystem::path& path, std::uintmax_t maximum)
	{
#ifdef _WIN32
		struct File { HANDLE handle; ~File() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); } } file{
			CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)};
		if (file.handle == INVALID_HANDLE_VALUE) return {};
		LARGE_INTEGER size{};
		if (!GetFileSizeEx(file.handle, &size) || size.QuadPart < 0) return {};
		const auto count = static_cast<std::uintmax_t>(size.QuadPart);
		if (count > maximum || count > (std::numeric_limits<DWORD>::max)()) return {};
		std::string bytes(static_cast<std::size_t>(count), '\0');
		DWORD read = 0;
		if (!ReadFile(file.handle, bytes.data(), static_cast<DWORD>(count), &read, nullptr) || read != count) return {};
		return bytes;
#else
		std::ifstream stream(path, std::ios::binary | std::ios::ate);
		if (!stream) return {};
		const auto count = stream.tellg();
		if (count < 0 || static_cast<std::uintmax_t>(count) > maximum) return {};
		std::string bytes(static_cast<std::size_t>(count), '\0');
		stream.seekg(0);
		if (!stream.read(bytes.data(), static_cast<std::streamsize>(count))) return {};
		return bytes;
#endif
	}
}
