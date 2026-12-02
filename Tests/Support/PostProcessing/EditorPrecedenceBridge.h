// Installed-editor evidence only. This bridge has no production-build entry.
#pragma once
#if defined(TERRAENGINE_EDITOR_PRECEDENCE_VALIDATION)
#include "Renderer/GraphicsSettings/GameViewGraphicsSettings.h"
#include "Renderer/Frame/GraphicsViewPublicationEvidence.h"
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
	// Independent copied owners from the same normal UI update. Prospective
	// settings remain explicitly pending and never stand in for accepted roots.
	struct PanelObservationContext
	{
		std::optional<Renderer::GraphicsViewPublicationEvidence> sealedPublication;
		std::shared_ptr<const GraphicsSettingsSnapshot> pendingSettings;
		std::optional<GraphicsRequestReceipt> pendingReceipt;
		GraphicsRevision pendingBaseRevision = 0;
		std::shared_ptr<const GraphicsAcceptedIntent> pendingIntent;
		std::shared_ptr<const GraphicsSettingsSnapshot> sceneEffective;
		// The merged graphics snapshot can advance with Game settings. This
		// revision belongs to the separately accepted Scene View controls.
		std::optional<GraphicsRevision> sceneRevision;
		std::optional<GraphicsViewIdentity> sceneView;
		std::optional<GraphicsLifecycleStamp> sceneLifecycle;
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
			const std::optional<GraphicsRequestReceipt>& managedReceipt,
			const PanelObservationContext& context = {});
	private:
		Bridge();
		struct Impl;
		std::unique_ptr<Impl> impl;
	};
}
#endif
