#include "WaterOutdoorAuthoringControls.h"
#include "AssetDatabase.h"
#include "Resource/ResourceManager.h"
#include "Water/WaterSystem.h"
#include "Water/WaterOutdoorPreparation.h"
#include <imgui.h>
#include <algorithm>
namespace TerraEngine::Editor::WaterAuthoring
{
	const char* PresetLabel(Water::WaterPreset p) noexcept {switch(p){case Water::WaterPreset::Pool:return "Pool";case Water::WaterPreset::Lake:return "Lake";case Water::WaterPreset::River:return "River";case Water::WaterPreset::Ocean:return "Ocean";}return "Unknown";}
	namespace
	{
		bool SameRing(const Water::WaterRing& a,const Water::WaterRing& b){return a.vertices==b.vertices;}
		bool SameRings(const std::vector<Water::WaterRing>& a,const std::vector<Water::WaterRing>& b){return a.size()==b.size()&&std::equal(a.begin(),a.end(),b.begin(),SameRing);}
		bool SameRiver(const Water::WaterRiverInput& a,const Water::WaterRiverInput& b){
			if(a.maximumMiterRatio!=b.maximumMiterRatio||a.knots.size()!=b.knots.size())return false;
			for(std::size_t i=0;i<a.knots.size();++i){const auto& x=a.knots[i];const auto& y=b.knots[i];if(x.positionMetres!=y.positionMetres||x.elevationMetres!=y.elevationMetres||x.widthMetres!=y.widthMetres||x.downstreamSpeedMetresPerSecond!=y.downstreamSpeedMetresPerSecond||x.bottomDepthMetres!=y.bottomDepthMetres)return false;}return true;
		}
		bool Ring(const char* label,Water::WaterRing& ring,std::size_t& total){
			bool changed=false;ImGui::PushID(label);
			if(ImGui::TreeNode(label)){
				ImGui::TextUnformatted("Local XZ metres; the last point closes to the first. Do not repeat the first point.");
				std::optional<std::size_t> remove;
				for(std::size_t i=0;i<ring.vertices.size();++i){ImGui::PushID(static_cast<int>(i));ImGui::Text("Point %u",static_cast<unsigned>(i));
					changed|=ImGui::InputDouble("X (m)",&ring.vertices[i].x,.1,1,"%.4f");changed|=ImGui::InputDouble("Z (m)",&ring.vertices[i].y,.1,1,"%.4f");
					ImGui::BeginDisabled(ring.vertices.size()<=3);if(ImGui::SmallButton("Remove point"))remove=i;ImGui::EndDisabled();ImGui::PopID();}
				if(remove){ring.vertices.erase(ring.vertices.begin()+*remove);--total;changed=true;}
				ImGui::BeginDisabled(total>=Water::kMaximumWaterBoundaryVertices);
				if(ImGui::Button("Add point")){const auto p=ring.vertices.empty()?glm::dvec2{}:ring.vertices.back()+glm::dvec2(1,0);ring.vertices.push_back(p);++total;changed=true;}ImGui::EndDisabled();ImGui::TreePop();
			}ImGui::PopID();return changed;
		}
		bool Rings(const char* label,std::vector<Water::WaterRing>& rings,std::size_t& total){
			bool changed=false;ImGui::PushID(label);
			if(ImGui::TreeNode(label)){
				std::optional<std::size_t> remove;
				for(std::size_t i=0;i<rings.size();++i){ImGui::PushID(static_cast<int>(i));changed|=Ring("Contour",rings[i],total);if(ImGui::SmallButton("Remove contour"))remove=i;ImGui::PopID();}
				if(remove){total-=rings[*remove].vertices.size();rings.erase(rings.begin()+*remove);changed=true;}
				ImGui::BeginDisabled(rings.size()>=Water::kMaximumWaterBoundaryCutouts||total>Water::kMaximumWaterBoundaryVertices-3);
				if(ImGui::Button("Add contour")){rings.push_back({{{-.5,-.5},{.5,-.5},{0,.5}}});total+=3;changed=true;}ImGui::EndDisabled();ImGui::TreePop();
			}ImGui::PopID();return changed;
		}
	}
	std::optional<WaterBodyComponent> MakeOutdoorDefaults(Water::WaterPreset preset,std::string& reason){
		if(preset!=Water::WaterPreset::Lake&&preset!=Water::WaterPreset::River&&preset!=Water::WaterPreset::Ocean){reason="Choose Lake, River or Ocean.";return {};}
		WaterBodyComponent candidate;candidate.preset=preset;candidate.waves=Water::MakeDefaultWaterAuthoredWaves(preset);
		if(preset==Water::WaterPreset::Lake){candidate.boundary.poolSizeMetres={20,16};candidate.boundary.bottomDepthMetres=3;candidate.boundary.outer.vertices={{-10,-8},{10,-8},{10,8},{-10,8}};}
		// River comes from the real native built-in path; Ocean starts with no dry
		// exclusions. Inactive fields retain valid defaults for later preset edits.
		if(!WaterBodyComponent::ValidateCompleteAuthored(candidate,reason))return {};return candidate;
	}
	std::optional<Creation> BuildOutdoorCreation(const CreateContext& context,Water::WaterPreset preset,std::string id,std::string& reason){
		const auto defaults=MakeOutdoorDefaults(preset,reason);if(!defaults)return {};
		auto result=BuildPoolCreation(context,std::move(id),reason);if(!result)return {};
		Scene::TransactionalMutationBuilder patch("outdoor-defaults",Scene::TransactionOrigin::Editor);
		patch.UpdateComponentProperty(Scene::LocalObject(result->localObjectId),std::string(WaterBodyComponent::kComponentName),"boundary",Reflection::Variant{defaults->boundary})
			.UpdateComponentProperty(Scene::LocalObject(result->localObjectId),std::string(WaterBodyComponent::kComponentName),"waves",Reflection::Variant{defaults->waves})
			.UpdateComponentProperty(Scene::LocalObject(result->localObjectId),std::string(WaterBodyComponent::kComponentName),"preset",Reflection::Variant{static_cast<std::uint32_t>(preset)});
		auto operations=std::move(patch.Build().writeSet.operations);for(auto& op:operations)result->transaction.writeSet.operations.push_back(std::move(op));
		result->transaction.undoGroupName=std::string("Create Water ")+PresetLabel(preset);
		result->transaction.originName=std::string("CreateWater")+PresetLabel(preset);
		for(auto& op:result->transaction.writeSet.operations)if(op.kind==Scene::TransactionWriteKind::CreateObject)op.displayName=PresetLabel(preset);
		return result;
	}
	std::optional<Edit> BuildOutdoorEdit(const Snapshot& source,const WaterBodyComponent& candidate,std::string id,std::string label,std::string& reason){
		bool observed=false;for(const auto& row:source.observations.objects)observed|=row.objectId==source.target.identity.objectId&&row.lifetimeGeneration==source.target.identity.objectGeneration&&row.componentGeneration==source.target.componentGeneration&&row.transformRevision==source.target.pose.transformRevision;
		if(!observed||source.target.identity.objectId==EMPTY_UUID||!source.target.identity.objectGeneration||!source.target.componentGeneration||!source.target.identity.sceneGeneration||source.observations.sceneGeneration!=source.target.identity.sceneGeneration||source.authored.preset==Water::WaterPreset::Pool||candidate.preset!=source.authored.preset||id.empty()){reason="Outdoor edit requires its exact protected same-preset snapshot.";return {};}
		if(!WaterBodyComponent::ValidateCompleteAuthored(candidate,reason))return {};if(SameAuthored(source.authored,candidate)){reason.clear();return {};}
		Scene::TransactionalMutationBuilder builder(std::move(id),Scene::TransactionOrigin::Editor,"EditOutdoorWater");builder.SetUndoGroup(std::move(label));
		builder.ExpectAuthoredComponentValue({source.target.identity.objectId,source.target.identity.sceneGeneration,source.target.identity.objectGeneration,source.target.componentGeneration,std::string(WaterBodyComponent::kComponentName),std::make_shared<TypedPreparedComponentValue<WaterBodyComponent>>(source.authored)});
		const auto object=source.target.identity.objectId;const auto component=std::string(WaterBodyComponent::kComponentName);
		if(source.authored.quality!=candidate.quality)builder.UpdateComponentProperty(object,component,"quality",Reflection::Variant{candidate.quality});
		if(!Water::SameWaterAuthoredWaves(source.authored.waves,candidate.waves))builder.UpdateComponentProperty(object,component,"waves",Reflection::Variant{candidate.waves});
		// One complete candidate, one protected transaction, one undo entry. Data
		// fields stay typed; no JSON roundtrip or live per-point setter is involved.
		builder.UpdateComponentProperty(object,component,"boundary",Reflection::Variant{candidate.boundary});
		if(!SameRiver(source.authored.river,candidate.river))builder.UpdateComponentProperty(object,component,"river",Reflection::Variant{candidate.river});
		if(!SameRings(source.authored.oceanExclusions,candidate.oceanExclusions))builder.UpdateComponentProperty(object,component,"oceanExclusions",Reflection::Variant{candidate.oceanExclusions});
		if(source.authored.shoreDepthAsset!=candidate.shoreDepthAsset)builder.UpdateComponentProperty(object,component,"shoreDepthAsset",Reflection::Variant{candidate.shoreDepthAsset});
		if(source.authored.active!=candidate.active)builder.UpdateComponentProperty(object,component,"active",Reflection::Variant{candidate.active});
		if(source.authored.priority!=candidate.priority)builder.UpdateComponentProperty(object,component,"priority",Reflection::Variant{candidate.priority});
		if(source.authored.localDisturbancesEnabled!=candidate.localDisturbancesEnabled)builder.UpdateComponentProperty(object,component,"localDisturbancesEnabled",Reflection::Variant{candidate.localDisturbancesEnabled});
		if(source.authored.localDisplacementEnabled!=candidate.localDisplacementEnabled)builder.UpdateComponentProperty(object,component,"localDisplacementEnabled",Reflection::Variant{candidate.localDisplacementEnabled});
		if(source.authored.appearance.surfaceColorLinear!=candidate.appearance.surfaceColorLinear)builder.UpdateComponentProperty(object,component,"surfaceColorLinear",Reflection::Variant{candidate.appearance.surfaceColorLinear});
		if(source.authored.appearance.surfaceOpacity!=candidate.appearance.surfaceOpacity)builder.UpdateComponentProperty(object,component,"surfaceOpacity",Reflection::Variant{candidate.appearance.surfaceOpacity});
		if(source.authored.appearance.absorptionPerMetre!=candidate.appearance.absorptionPerMetre)builder.UpdateComponentProperty(object,component,"absorptionPerMetre",Reflection::Variant{candidate.appearance.absorptionPerMetre});
		if(source.authored.appearance.indexOfRefraction!=candidate.appearance.indexOfRefraction)builder.UpdateComponentProperty(object,component,"indexOfRefraction",Reflection::Variant{candidate.appearance.indexOfRefraction});
		if(source.authored.appearance.smoothness!=candidate.appearance.smoothness)builder.UpdateComponentProperty(object,component,"smoothness",Reflection::Variant{candidate.appearance.smoothness});
		if(source.authored.appearance.reflectionStrength!=candidate.appearance.reflectionStrength)builder.UpdateComponentProperty(object,component,"reflectionStrength",Reflection::Variant{candidate.appearance.reflectionStrength});
		if(source.authored.appearance.refractionStrength!=candidate.appearance.refractionStrength)builder.UpdateComponentProperty(object,component,"refractionStrength",Reflection::Variant{candidate.appearance.refractionStrength});
		if(source.authored.appearance.causticsStrength!=candidate.appearance.causticsStrength)builder.UpdateComponentProperty(object,component,"causticsStrength",Reflection::Variant{candidate.appearance.causticsStrength});
		if(source.authored.appearance.underwaterColorLinear!=candidate.appearance.underwaterColorLinear)builder.UpdateComponentProperty(object,component,"underwaterColorLinear",Reflection::Variant{candidate.appearance.underwaterColorLinear});
		if(source.authored.appearance.visibilityMetres!=candidate.appearance.visibilityMetres)builder.UpdateComponentProperty(object,component,"visibilityMetres",Reflection::Variant{candidate.appearance.visibilityMetres});
		auto transaction=builder.Build();auto conditions=std::move(transaction.readSet.componentValues);transaction.readSet=source.observations;
		transaction.readSet.componentValues.insert(transaction.readSet.componentValues.end(),conditions.begin(),conditions.end());reason.clear();return Edit{std::move(transaction),{source.target,source.authored}};
	}
	void DrawWaterAuthoringDiagnostics(const Snapshot& source,const WaterBodyComponent& candidate)
	{
		const auto publication=Water::WaterSystem::Instance().AcquirePublication();
		std::shared_ptr<const Water::WaterPreparedBody> accepted;
		// Even a last-good owner belongs to one exact attachment and transform.
		// Never show another object's or a previous scene's values as this body's.
		if(publication.current&&publication.current->sceneGeneration==source.target.identity.sceneGeneration)
			for(const auto& body:publication.current->bodies)
				if(body&&body->identity.objectId==source.target.identity.objectId
					&&body->identity.objectGeneration==source.target.identity.objectGeneration
					&&body->componentGeneration==source.target.componentGeneration
					&&body->transformRevision==source.target.pose.transformRevision){accepted=body;break;}
		ImGui::TextUnformatted("Requested / accepted Water work");
		ImGui::Text("Draft budgets: waves %u; local disturbance %u",candidate.quality.waveTriangleBudget,candidate.quality.localDisturbanceTriangleBudget);
		// Report only the channels that can contribute to the live surface.
		ImGui::Text("Draft channels: reflection %s; caustics %s",candidate.quality.reflectionEnabled?"on":"off",candidate.quality.causticsEnabled?"on":"off");
		if(accepted){
			ImGui::Text("Accepted budgets: waves %u; local disturbance %u",accepted->quality.waveTriangleBudget,accepted->quality.localDisturbanceTriangleBudget);
			ImGui::Text("Accepted channels: reflection %s; caustics %s",accepted->quality.reflectionEnabled?"on":"off",accepted->quality.causticsEnabled?"on":"off");
			if(accepted->identity.authoredRevision!=source.target.identity.authoredRevision)
				ImGui::TextWrapped("Last-good publication predates the current authored revision. Draft values are not yet accepted.");
			else if(accepted->quality!=candidate.quality)
				ImGui::TextWrapped("The draft differs from this body's accepted quality. Apply requests a new publication; retained values remain usable on rejection.");
		}else ImGui::TextWrapped("No accepted publication matches this body's current scene, attachment and transform.");
		// Registration proves metadata availability, not decoding or spatial grid
		// coverage. Actual accepted resource generation is shown independently.
		if(candidate.shoreDepthAsset!=EMPTY_UUID){
			const auto registered=ResourceManager::Instance().CaptureWaterShoreDepth(candidate.shoreDepthAsset);
			if(!registered)ImGui::TextWrapped("Requested depth asset is not registered. Reimport it; uniform depth is an explicit authored alternative.");
			else {
				ImGui::Text("Registered depth generation: %llu",static_cast<unsigned long long>(registered->generation));
				const auto depth=accepted&&accepted->outdoor?accepted->outdoor->shoreDepth:nullptr;
				if(depth&&depth->identity.assetId==registered->assetId&&depth->identity.generation==registered->generation)
					ImGui::TextWrapped("Accepted depth uses that registered generation. Samples outside its valid grid may still use uniform authored depth.");
				else ImGui::TextWrapped("This registered depth generation is not present in the matching accepted body. Registration alone does not establish decoding or coverage.");
			}
		}else ImGui::TextWrapped("Requested depth: uniform authored depth (no linked resource).");
		ImGui::TextWrapped("Accepted CPU settings do not establish rendered cost or GPU completion.");
	}
	bool DrawOutdoorFields(WaterBodyComponent& candidate){
		bool changed=false;ImGui::Text("Preset: %s",PresetLabel(candidate.preset));
		if(candidate.preset==Water::WaterPreset::Lake){
			std::size_t total=candidate.boundary.outer.vertices.size();for(const auto& ring:candidate.boundary.cutouts)total+=ring.vertices.size();
			changed|=Ring("Lake shoreline",candidate.boundary.outer,total);changed|=Rings("Lake dry islands and cutouts",candidate.boundary.cutouts,total);
		}else if(candidate.preset==Water::WaterPreset::River){
			ImGui::TextUnformatted("Ordered native polyline, not an independently evaluated spline. Local XZ/elevation in metres.");
			changed|=ImGui::InputDouble("Maximum bank miter ratio",&candidate.river.maximumMiterRatio,.1,1,"%.3f");
			std::optional<std::size_t> remove;
			for(std::size_t i=0;i<candidate.river.knots.size();++i){ImGui::PushID(static_cast<int>(i));if(ImGui::TreeNode("River point","River point %u",static_cast<unsigned>(i))){auto& knot=candidate.river.knots[i];
				changed|=ImGui::InputDouble("X (m)",&knot.positionMetres.x,.1,1,"%.4f");changed|=ImGui::InputDouble("Z (m)",&knot.positionMetres.y,.1,1,"%.4f");
				changed|=ImGui::InputDouble("Elevation above waterline (m)",&knot.elevationMetres,.1,1,"%.4f");changed|=ImGui::InputDouble("Width (m)",&knot.widthMetres,.1,1,"%.3f");
				changed|=ImGui::InputDouble("Downstream speed (m/s)",&knot.downstreamSpeedMetresPerSecond,.1,1,"%.3f");changed|=ImGui::InputDouble("Bottom depth (m)",&knot.bottomDepthMetres,.1,1,"%.3f");
				ImGui::BeginDisabled(candidate.river.knots.size()<=2);if(ImGui::SmallButton("Remove river point"))remove=i;ImGui::EndDisabled();ImGui::TreePop();}ImGui::PopID();}
			if(remove){candidate.river.knots.erase(candidate.river.knots.begin()+*remove);changed=true;}
			ImGui::BeginDisabled(candidate.river.knots.size()>=Water::kMaximumWaterRiverKnots);
			if(ImGui::Button("Add river point")){auto knot=candidate.river.knots.empty()?Water::WaterRiverKnot{}:candidate.river.knots.back();knot.positionMetres.x+=5;candidate.river.knots.push_back(knot);changed=true;}ImGui::EndDisabled();
		}else if(candidate.preset==Water::WaterPreset::Ocean){
			std::size_t total=0;for(const auto& ring:candidate.oceanExclusions)total+=ring.vertices.size();changed|=Rings("Ocean dry exclusions",candidate.oceanExclusions,total);
			ImGui::TextUnformatted("Exclusions author dry contours. They do not define an artificial finite ocean edge.");
		}
		if(candidate.preset!=Water::WaterPreset::Pool){
			if (candidate.preset == Water::WaterPreset::Lake || candidate.preset == Water::WaterPreset::Ocean)
			{
				// Only actual imported depth assets are offered. Runtime uses the
				// registered immutable owner after the complete edit commits.
				const auto label = candidate.shoreDepthAsset == EMPTY_UUID
					? std::string("Uniform authored depth") : ToHexString(candidate.shoreDepthAsset);
				if (ImGui::BeginCombo("Shore-depth asset", label.c_str()))
				{
					if (ImGui::Selectable("Uniform authored depth", candidate.shoreDepthAsset == EMPTY_UUID))
					{
						candidate.shoreDepthAsset = EMPTY_UUID;
						changed = true;
					}
					for (const auto& [path, asset] : AssetDatabase::Instance().GetAssets())
					{
						if (asset.importerName != "WaterShoreDepthImporter"
							|| !ResourceManager::Instance().CaptureWaterShoreDepth(asset.guid))
							continue;
						ImGui::PushID(ToHexString(asset.guid).c_str());
						if (ImGui::Selectable(asset.sourcePath.filename().string().c_str(), candidate.shoreDepthAsset == asset.guid))
						{
							candidate.shoreDepthAsset = asset.guid;
							changed = true;
						}
						ImGui::PopID();
					}
					ImGui::EndCombo();
				}
				if (candidate.shoreDepthAsset != EMPTY_UUID
					&& !ResourceManager::Instance().CaptureWaterShoreDepth(candidate.shoreDepthAsset))
					ImGui::TextWrapped("Water depth asset %s is unavailable. Reimport the asset or select uniform depth.", label.c_str());
			}
			ImGui::TextWrapped("These are detached numeric outlines. Apply validates the entire body; Cancel restores the accepted values. Invalid intermediate points never change the scene.");
		}return changed;
	}
}
