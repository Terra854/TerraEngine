// Shore-depth asset JSON is a detached grid. Null cells declare uncovered depth.
#include "Water/WaterShoreDepthAsset.h"

#include <nlohmann/json.hpp>
#include <charconv>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include "Runtime/ContentMount/ContentMount.h"
#include <string>
#include <system_error>

namespace TerraEngine::Water
{
	namespace
	{
		using Json = nlohmann::json;

		bool ReadCell(const Json& value, std::int64_t& result)
		{
			if (!value.is_string())
				return false;
			const auto& text = value.get_ref<const std::string&>();
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
			return error == std::errc{} && end == text.data() + text.size() && std::to_string(result) == text;
		}

		bool ReadMetric(const Json& value, double& result)
		{
			if (!value.is_number())
				return false;
			result = value.get<double>();
			return std::isfinite(result);
		}

		bool ReadOrigin(const Json& value, Scene::WorldPosition& result)
		{
			if (!value.is_object() || value.size() != 2u || !value.contains("cell") || !value.contains("offsetMetres"))
				return false;
			const auto& cell = value["cell"];
			const auto& offsets = value["offsetMetres"];
			if (!cell.is_object() || cell.size() != 3u || !cell.contains("x") || !cell.contains("y") || !cell.contains("z")
				|| !offsets.is_array() || offsets.size() != 3u)
				return false;
			if (!ReadCell(cell["x"], result.cell.x) || !ReadCell(cell["y"], result.cell.y)
				|| !ReadCell(cell["z"], result.cell.z)
				|| !ReadMetric(offsets[0], result.offsetMetres.x) || !ReadMetric(offsets[1], result.offsetMetres.y)
				|| !ReadMetric(offsets[2], result.offsetMetres.z))
				return false;

			// Requiring the authored canonical representation avoids aliasing a
			// different origin across a cook or a physical-world rebase.
			const auto normalized = Scene::NormalizeWorldPosition(result);
			return normalized.Succeeded() && normalized.position == result;
		}
	}

	// A new loose import can inspect the authored identity. Runtime and staged
	// reimports always pass an existing UUID and require exact equality.
	static WaterShoreDepthAssetResult DecodeDepth(std::string_view bytes, WaterResourceIdentity resource, bool inspectSource)
	{
		if (bytes.empty() || bytes.size() > kMaximumWaterShoreDepthAssetBytes)
			return {WaterShoreDepthAssetStatus::ByteLimit};
		if ((!inspectSource && resource.assetId == EMPTY_UUID) || resource.generation == 0)
			return {WaterShoreDepthAssetStatus::InvalidOwner};

		try
		{
			// Our schema needs at most three nested objects/arrays. A hard
			// parser bound also limits invalid input before constructing a grid.
			const auto boundNesting = [](int depth, Json::parse_event_t, Json&) {
				if (depth > 4)
					throw std::invalid_argument("Water shore-depth JSON is nested too deeply.");
				return true;
			};
			const auto document = Json::parse(bytes.begin(), bytes.end(), boundNesting, false);
			if (!document.is_object() || document.size() != 7u + document.contains("foamAttenuation") + document.contains("waveAttenuation")
				|| !document.contains("schemaVersion")
				|| !document["schemaVersion"].is_number_unsigned() || document["schemaVersion"] != 1u
				|| !document.contains("assetId") || !document["assetId"].is_string()
				|| !document.contains("width") || !document["width"].is_number_unsigned()
				|| !document.contains("height") || !document["height"].is_number_unsigned()
				|| !document.contains("origin") || !document.contains("sampleSpacingMetres")
				|| !document.contains("depthMetres"))
				return {};

			const auto identity = ParseUUID(document["assetId"].get_ref<const std::string&>());
			if (!identity || *identity == EMPTY_UUID || (!inspectSource && *identity != resource.assetId))
				return {WaterShoreDepthAssetStatus::InvalidOwner};
			resource.assetId = *identity;

			const auto width = document["width"].get<std::uint64_t>();
			const auto height = document["height"].get<std::uint64_t>();
			if (width < 2u || height < 2u || width > kMaximumWaterDepthAxisSamples || height > kMaximumWaterDepthAxisSamples)
				return {WaterShoreDepthAssetStatus::InvalidDepthField, WaterDepthReason::InputLimit};

			const auto& depths = document["depthMetres"];
			const auto& spacing = document["sampleSpacingMetres"];
			auto input = std::make_shared<WaterShoreDepthInput>();
			input->identity = resource;
			input->width = static_cast<std::uint32_t>(width);
			input->height = static_cast<std::uint32_t>(height);
			if (!depths.is_array() || depths.size() != width * height || !ReadOrigin(document["origin"], input->origin)
				|| !spacing.is_array() || spacing.size() != 2u
				|| !ReadMetric(spacing[0], input->sampleSpacingMetres.x)
				|| !ReadMetric(spacing[1], input->sampleSpacingMetres.y))
				return {};

			input->depthMetres.resize(depths.size());
			input->valid.resize(depths.size(), 1u);
			for (std::size_t index = 0; index < depths.size(); ++index)
			{
				if (depths[index].is_null())
					input->valid[index] = 0u;
				else if (!ReadMetric(depths[index], input->depthMetres[index]))
					return {};
			}
			// Optional weights share the copied depth grid and asset identity.
			// The prepared field checks the extra physical continuity constraints.
			const auto readWeights = [&](const char *name, std::vector<double> &weights) {
				if (!document.contains(name)) return true;
				const auto &values = document[name];
				if (!values.is_array() || values.size() != width * height) return false;
				weights.resize(values.size());
				for (std::size_t i = 0; i < values.size(); ++i)
					if (!ReadMetric(values[i], weights[i]) || weights[i] < 0 || weights[i] > 1) return false;
				return true;
			};
			if (!readWeights("foamAttenuation", input->foamAttenuation) || !readWeights("waveAttenuation", input->waveAttenuation))
				return {};
			// The same production kernel checks metric ranges and canonical
			// reach. Export and runtime can use one typed asset validity rule.
			const auto prepared = PrepareWaterShoreDepth(*input);
			if (!prepared.Succeeded())
				return {WaterShoreDepthAssetStatus::InvalidDepthField, prepared.reason};

			return {WaterShoreDepthAssetStatus::Decoded, WaterDepthReason::None, std::move(input)};
		}
		catch (const std::exception&)
		{
			return {};
		}
	}
	WaterShoreDepthAssetResult DecodeWaterShoreDepthAsset(std::string_view bytes, WaterResourceIdentity resource)
	{
		return DecodeDepth(bytes, resource, false);
	}

	static WaterShoreDepthAssetResult ReadLooseDepth(
		const std::filesystem::path& path, WaterResourceIdentity identity, bool inspectSource)
	{
		std::ifstream source(path, std::ios::binary | std::ios::ate);
		const auto count = source ? source.tellg() : std::streampos(-1);
		if (count <= std::streampos(0))
			return {WaterShoreDepthAssetStatus::Unavailable};
		if (static_cast<std::uintmax_t>(count) > kMaximumWaterShoreDepthAssetBytes)
			return {WaterShoreDepthAssetStatus::ByteLimit};
		std::string bytes(static_cast<std::size_t>(count), '\0');
		source.seekg(0);
		if (!source.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))
			|| source.peek() != std::char_traits<char>::eof())
			return {WaterShoreDepthAssetStatus::Unavailable};
		return DecodeDepth(bytes, identity, inspectSource);
	}

	WaterShoreDepthAssetResult InspectWaterShoreDepthAssetSource(const std::filesystem::path& path)
	{
		return ReadLooseDepth(path, {EMPTY_UUID, 1u}, true);
	}

	WaterShoreDepthAssetResult LoadWaterShoreDepthAsset(const WaterShoreDepthRequest& request)
	{
		if (request.assetId == EMPTY_UUID || request.generation == 0 || request.nativePath.empty())
			return {WaterShoreDepthAssetStatus::InvalidOwner};
		const WaterResourceIdentity identity{request.assetId, request.generation};
		if (request.mounted)
		{
			auto& mount = ContentMount::Instance();
			if (request.logicalPath.empty() || request.archivePath.empty() || mount.GetArchivePath() != request.archivePath)
				return {WaterShoreDepthAssetStatus::Stale};
			auto data = mount.ReadAllChecked(request.logicalPath, kMaximumWaterShoreDepthAssetBytes);
			if (data.status == ContentReadStatus::ReadLimitExceeded)
				return {WaterShoreDepthAssetStatus::ByteLimit};
			if (!data.Succeeded())
				return {WaterShoreDepthAssetStatus::Unavailable};
			if (data.entry.entryHash != request.entryHash || data.entry.logicalSize != request.entryBytes
				|| mount.GetArchivePath() != request.archivePath)
				return {WaterShoreDepthAssetStatus::Stale};
			return DecodeWaterShoreDepthAsset(
				{reinterpret_cast<const char*>(data.bytes.data()), data.bytes.size()}, identity);
		}

		return ReadLooseDepth(request.nativePath, identity, false);
	}

}
