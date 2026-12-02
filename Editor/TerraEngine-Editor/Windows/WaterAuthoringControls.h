// Small copied-data editor support. Queue admission is distinct from a real
// protected receipt; no helper writes live components or owns a receipt drain.
#pragma once
#include "WaterAuthoringHandles.h"
#include <array>

class ObjectManager;
namespace TerraEngine::Scene { class SceneMutationQueue;struct EditorTransactionCompletion; }
namespace TerraEngine::Editor::WaterAuthoring
{
	enum class HandleMode { Footprint, Waterline, Depth, Yaw };
	bool SameAttachment(const Target&,const Target&) noexcept;
	std::optional<Snapshot> Capture(ObjectManager&,UUID,std::string& reason);
	class PendingEdits
	{
	public:
		bool IsPendingFor(const Target&) const noexcept;
		bool Enqueue(Edit,Scene::SceneMutationQueue&,std::string& reason);
		bool EnqueueStructure(Scene::Transaction,Target,Scene::SceneMutationQueue&,std::string& reason);
		std::optional<Target> Observe(const Scene::EditorTransactionCompletion&);
		void RetireScene(std::uint64_t currentScene) noexcept;
		void ClearMessageFor(const Target&) noexcept;
		const std::string* MessageFor(const Target&) const noexcept;
	private:
		struct Pending {std::string transactionId;Target target;};
		std::array<std::optional<Pending>,8> pending;
		std::optional<Target> messageTarget;
		std::string message;
		bool Publish(Scene::Transaction,Target,Scene::SceneMutationQueue&,std::string& reason);
	};
}
