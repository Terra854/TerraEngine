// Protected Water edits compare exact authored values and attachment lifetimes.
#include "TestHarness.h"
#include "Components/WaterBodyComponent.h"
#include "Core/Object/ObjectManager.h"
#include "Scene/TransactionalMutation.h"

namespace TerraEngine::Tests
{
	namespace
	{
		using namespace Scene;
		struct Fixture
		{
			ObjectManager& objects = ObjectManager::instance();
			Object first, second;
			Fixture() { objects.clear(); first=objects.createObject("First Pool");second=objects.createObject("Second Pool");objects.AddComponent<WaterBodyComponent>(first);objects.AddComponent<WaterBodyComponent>(second); }
			~Fixture() { objects.clear(); }
			UUID Id(const Object& object) { return objects.getUUID(object); }
			TransactionAuthoredComponentObservation Expected(const Object& object)
			{
				auto* water=objects.GetComponent<WaterBodyComponent>(object);auto lock=water->acquireReadLock();
				return {Id(object),objects.GetSceneGeneration(),objects.getObjectLifetimeGeneration(object),objects.getObjectComponentGeneration(object),
					std::string(WaterBodyComponent::kComponentName),std::make_shared<TypedPreparedComponentValue<WaterBodyComponent>>(*water)};
			}
			Transaction Edit(const Object& object, double width, std::string id, bool condition=true)
			{
				TransactionalMutationBuilder builder(std::move(id),TransactionOrigin::Test,"WaterAuthoringRegression");
				builder.ObserveScene(objects).ObserveObject(objects,Id(object));
				if(condition) builder.ExpectAuthoredComponentValue(Expected(object));
				builder.UpdateComponentProperty(Id(object),std::string(WaterBodyComponent::kComponentName),"widthMetres",Reflection::Variant{width});
				return builder.Build();
			}
			double Width(const Object& object) { return objects.GetComponent<WaterBodyComponent>(object)->GetWidthMetres(); }
		};
	}
	void RegisterWaterPreconditionTests(TestRegistry& registry)
	{
		registry.Add("Water.Authoring.ExpectedValuesIgnoreOtherBodyAndSameValueRevision",[](TestContext& context) {
			Fixture f;auto pending=f.Edit(f.first,4,"pending");
			context.Expect(CommitTransaction(f.objects,f.Edit(f.second,5,"other",false)).status==TransactionStatus::Committed,"Different body edit should commit.");
			context.Expect(CommitTransaction(f.objects,f.Edit(f.first,2,"same",false)).status==TransactionStatus::Committed,"Same-value write should commit despite advancing global revision.");
			context.Expect(CommitTransaction(f.objects,pending).status==TransactionStatus::Committed,"Exact first-body values still match, independent of global Water revision.");
			context.Expect(f.Width(f.first)==4 && f.Width(f.second)==5,"Independent edits should be preserved.");
		});
		registry.Add("Water.Authoring.StaleValuesRejectWholeTransaction",[](TestContext& context) {
			Fixture f;auto pending=f.Edit(f.first,4,"pending");
			pending.writeSet.operations.insert(pending.writeSet.operations.begin(),f.Edit(f.second,9,"other-intent",false).writeSet.operations.front());
			context.Expect(CommitTransaction(f.objects,f.Edit(f.first,3,"newer",false)).status==TransactionStatus::Committed,"Newer edit should commit first.");
			context.Expect(CommitTransaction(f.objects,pending).status!=TransactionStatus::Committed,"Old baseline must reject before any writes.");
			context.Expect(f.Width(f.first)==3 && f.Width(f.second)==2,"Stale read condition must preserve newer value and untouched second body.");
		});
		registry.Add("Water.Authoring.ReattachmentRejectsEqualValues",[](TestContext& context) {
			Fixture f;auto pending=f.Edit(f.first,4,"pending");
			f.objects.RemoveComponent<WaterBodyComponent>(f.first);f.objects.AddComponent<WaterBodyComponent>(f.first);
			context.Expect(CommitTransaction(f.objects,pending).status!=TransactionStatus::Committed,"Same default bytes do not restore an old attachment lifetime.");
			context.Expect(f.Width(f.first)==2,"Replacement component must retain its default.");
		});
		registry.Add("Water.Authoring.BuilderOwnsExpectedCopy",[](TestContext& context) {
			Fixture f;auto original=std::make_shared<TypedPreparedComponentValue<WaterBodyComponent>>(*f.objects.GetComponent<WaterBodyComponent>(f.first));
			auto observation=f.Expected(f.first);observation.expected=original;
			TransactionalMutationBuilder builder("copy",TransactionOrigin::Test);
			builder.ObserveScene(f.objects).ObserveObject(f.objects,f.Id(f.first)).ExpectAuthoredComponentValue(observation)
				.UpdateComponentProperty(f.Id(f.first),std::string(WaterBodyComponent::kComponentName),"widthMetres",Reflection::Variant{4.0});
			auto pending=builder.Build();original->value.SetWidthMetres(99);
			context.Expect(CommitTransaction(f.objects,pending).status==TransactionStatus::Committed,"Caller mutation cannot alter the builder-owned baseline.");
		});
		registry.Add("Water.Authoring.InvalidCandidateDoesNotBypassGeometry",[](TestContext& context) {
			Fixture f;auto pending=f.Edit(f.first,-1,"invalid");
			context.Expect(CommitTransaction(f.objects,pending).status!=TransactionStatus::Committed,"Matching read condition does not certify a replacement candidate.");
			context.Expect(f.Width(f.first)==2,"Rejected final geometry retains prior authoring.");
		});
		registry.Add("Water.Authoring.PublicationGroupRetainsConditions",[](TestContext& context) {
			Fixture f;TransactionPublicationGroup group;group.groupId="water-group";
			group.chunks.push_back(f.Edit(f.first,4,"a"));group.chunks.push_back(f.Edit(f.second,5,"b"));
			context.Expect(CommitTransaction(f.objects,f.Edit(f.first,3,"newer",false)).status==TransactionStatus::Committed,"Newer authoring should commit.");
			const auto result=CommitTransactionPublicationGroup(f.objects,group);
			context.Expect(result.status!=TransactionStatus::Committed,"Flattening must retain stale component conditions.");
			context.Expect(f.Width(f.first)==3 && f.Width(f.second)==2,"Group rejection must have no partial visibility.");
		});
	}
}
