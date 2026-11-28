// Installed-editor evidence only. This bridge has no production-build entry.
#pragma once
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
#include "Renderer/GraphicsSettings/GameViewGraphicsSettings.h"
#include <memory>
#include <optional>
#include <vector>

namespace TerraEngine::TestSupport::EditorPrecedence
{
	using namespace Renderer::GraphicsSettings;
	enum class Action { None, Open, Close, Patch, Unsupported };
	struct PanelField
	{
		GraphicsSettingId id = GraphicsSettingId::Invalid;
		std::optional<GraphicsValue> effective, requested, overrideValue;
		GameViewGraphicsSource source = GameViewGraphicsSource::Game;
		GraphicsRequestReason reason = GraphicsRequestReason::None;
		GameViewGraphicsClearReason clearReason = GameViewGraphicsClearReason::None;
	};
	struct Control
	{
		Action action = Action::None;
		std::vector<GraphicsSettingValue> patches;
	};
	class Bridge
	{
	public:
		// Explicit environment + existing absolute root + managed observation
		// authenticate a run/boot. No directory is created by this observer.
		static std::shared_ptr<Bridge> FromEnvironment();
		~Bridge();
		Control Poll(const std::shared_ptr<const GameViewGraphicsSettingsState>& state,
			const std::shared_ptr<const GraphicsSettingsSnapshot>& game, bool popupOpen);
		void Submitted(const GraphicsRequestReceipt& receipt);
		void Rejected(std::string detail);
		GraphicsRequestId PreviewReceiptId() const;
		GraphicsRequestId ManagedReceiptId() const;
		// The caller supplies fields from the normal panel read model after its
		// actual draw. Closed updates retain the last truly drawn panel model.
		void Observe(const std::shared_ptr<const GameViewGraphicsSettingsState>& state,
			const std::shared_ptr<const GraphicsSettingsSnapshot>& game, bool backendAvailable,
			bool panelDrawn, bool popupOpen, std::uint64_t updateSerial, bool firstAfterPublication,
			std::vector<PanelField> fields, const std::optional<GraphicsRequestReceipt>& previewReceipt,
			const std::optional<GraphicsRequestReceipt>& managedReceipt);
	private:
		Bridge();
		struct Impl;
		std::unique_ptr<Impl> impl;
	};
}
#endif
