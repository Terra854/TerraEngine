"""Faithful native-schema join regressions; synthetic inputs prove parser behavior only."""
import copy
import unittest
from score_water_interaction import collect, sampling

class Joins(unittest.TestCase):
    def fixture(self):
        owner = dict(frame=10,renderer=2,backend=2,view=2,sourceTarget=1,waterTarget=2,
                     waterRevision=8,waterEpoch=1,waterTick=7,frameSlot=0)
        source = dict(objectId="e3000000000000000000000000000002",objectGeneration="3",interactionGeneration="6",sceneGeneration="2")
        proof = dict(world=dict(id="1",generation="1"),frame=dict(id="1",generation="1"),
                     providerTick="7",completed=True,nativeAuthoritySerial="5",commandId="4")
        mark = dict(source=source,provider=proof,sequence="1",waterTime=dict(epoch="1"),
                    proofScope="ObservedOpticalOnly",applied=False,kind="Wake",intensity=.01)
        cpu = dict(kind="water-runtime-cpu-owners",proofScope="AcceptedProtectedCpuPublication",
                   publicationRevision="8",waterTime=dict(epoch="1",tick="7"),
                   actors=dict(contacts=dict(rows=[dict(observedMarks=[mark])])))
        event = dict(objectId=source["objectId"],objectGeneration=3,componentGeneration=6,
                     worldId=1,worldGeneration=1,physicsFrameId=1,physicsFrameGeneration=1,providerTick=7,sequence=1)
        return [cpu,dict(owner,kind="view-admitted",waterContacts=True),
                dict(owner,kind="water-contacts-submitted",events=[event]),
                dict(owner,kind="water-contacts-completed",useEpoch=4,observedEpoch=4)]

    def test_exact_native_join(self):
        self.assertEqual(collect(self.fixture())["completedNativeOpticalMarks"],1)
    def test_incomplete_fence(self):
        rows=self.fixture();rows[-1]["observedEpoch"]=3
        self.assertEqual(collect(rows)["completedNativeOpticalMarks"],0)
    def test_full_target_and_frame_owner(self):
        for field in ("frame","renderer","backend","view","sourceTarget","waterTarget","waterRevision","waterEpoch","waterTick","frameSlot"):
            rows=self.fixture();rows[-1][field]+=1
            self.assertEqual(collect(rows)["completedNativeOpticalMarks"],0,field)
    def test_source_provider_owner(self):
        for field in ("objectGeneration","componentGeneration","worldId","worldGeneration","physicsFrameId","physicsFrameGeneration","providerTick","sequence"):
            rows=self.fixture();rows[2]["events"][0][field]+=1
            self.assertEqual(collect(rows)["completedNativeOpticalMarks"],0,field)
    def test_no_cpu_root_substitution(self):
        rows=self.fixture();rows[0]["publicationRevision"]="9"
        self.assertEqual(collect(rows)["completedNativeOpticalMarks"],0)
    def test_repeated_owner_dedup(self):
        rows=self.fixture();rows.extend(copy.deepcopy(rows))
        self.assertEqual(collect(rows)["completedNativeOpticalMarks"],1)
    def test_conflicting_mark_rejected(self):
        rows=self.fixture();other=copy.deepcopy(rows[0]);other["actors"]["contacts"]["rows"][0]["observedMarks"][0]["intensity"] = .3;rows.append(other)
        with self.assertRaises(ValueError):collect(rows)
    def test_optical_never_means_applied(self):
        result=collect(self.fixture());self.assertEqual(result["physicalImpulseGrade"],"Unverified")
        self.assertEqual(result["retirementRaceGrade"],"Unverified")

class Sampling(unittest.TestCase):
    def fixture(self):
        point=dict(id="outside",domain="Surface",position=dict(cell=dict(x="0",y="0",z="0"),offsetMetres=[21,1,0]),authoredExpectedWet=False)
        cohorts=[]
        for tick in (10,910,1810):
            stamp=dict(sceneGeneration="2",publicationRevision=str(tick),epoch="1",tick=str(tick),seconds=tick/60)
            row=dict(id="outside",domain="Surface",status="Success",publication=stamp,wet=False,requested=dict(cell=["0","0","0"],offsetMetres=[21,1,0]))
            cohorts.append(dict(coherent=True,readStatus="Success",publication=stamp,rows=[row]))
        return dict(fixtureId="water-interaction-native-sampling-v1",status="Collected",pointsSha256="pin",abiVersion=1,nativeAbiVersion=1,scenario="original",attempts=cohorts),dict(scene="original",points=[point])
    def test_native_span(self):
        checkpoint,points=self.fixture()
        self.assertEqual(sampling(checkpoint,points,"pin")["nativeClockGrade"],"ObservedNative1800TickSpan")
    def test_no_fast_cohort_false_pass(self):
        checkpoint,points=self.fixture();checkpoint["attempts"][-1]["publication"]["tick"]="911"
        with self.assertRaises(ValueError):sampling(checkpoint,points,"pin")
    def test_exact_point_pin(self):
        checkpoint,points=self.fixture()
        with self.assertRaises(ValueError):sampling(checkpoint,points,"other")
    def test_no_self_reported_classification(self):
        checkpoint,points=self.fixture();checkpoint["attempts"][-1]["rows"][0]["wet"]=True
        with self.assertRaises(ValueError):sampling(checkpoint,points,"pin")

if __name__ == "__main__":unittest.main()
