"""Synthetic numerical/owner adversaries only; no app, GPU or ETW work."""
import copy, unittest, tempfile, json
from pathlib import Path
from unittest.mock import patch
import score_water_window as s

IDENTITY = dict(runNonce='a'*32, runId='mock', bootId='b'*32,
                startupScene='Scenes/Mock.terra', waterEnabled=True)

def native_rows():
	rows=[]
	for i in range(94):
		r={k: '1' for k in s.SCOPE};r.update(IDENTITY)
		r.update(kind='water-performance-frame-completed',schemaVersion=1,
		 startupScenePath=IDENTITY['startupScene'],frame=str(i+1),submitSerial=str(i+1),completionSerial=str(i+1),
		 width=1920,height=1080,aaMode=0,upscalingMode=0,opaqueRateAttachment=False,outputKind=2,
		 queuePresentResult=0,resourcesQualified=True,expectedAssetSetQualified=True,pipelinesQualified=True,
		 pendingAssetRequests='0',physicalAssetTasks='0',pendingGpuUploads='0',pendingPipelines='0',
		 expectedDrawCount='4',actualPreparedDrawCount='4',waterRecorded=True,waterTriangles='32',
		 monotonicPresentNs=str((i+1)*10**9),monotonicCompletionNs=str((i+1)*10**9+100),residencyReadySinceNs='1000000100',
		 waterTimingTargetGeneration='7',waterTimingView='8',waterTimingViewLifetime='2',waterTimingCommand='5',waterTimingQueryPool='3')
		rows.append(r)
	return rows

def gpu_rows(native):
	return [dict(kind='water-gpu-stage-completed',schemaVersion=1,effect='water-surface-chain',
	 frame=r['frame'],renderer='1',backend='1',view='8',settingsRevision='1',target='7',
	 outputKind=2,viewLifetime='2',frameSlot=0,queryPool='3',command='5',submitSerial='6',completionSerial='6',
	 availability=2,reason=0,timestampValidBits=32,timestampPeriodNs=1,queryStart=100,queryEnd=1000100,durationMs=1.0) for r in native]

class WindowTests(unittest.TestCase):
	def test_exact_native_window(self):
		selected,window=s.native_window(native_rows(),IDENTITY)
		self.assertEqual(len(selected),60);self.assertEqual(int(window['endNs'])-int(window['beginNs']),60*10**9)
		self.assertEqual(selected[0]['frame'],'32');self.assertFalse(window['displayLinked'])
	def test_startup_not_measured(self):
		with self.assertRaises(s.pm.Missing):s.native_window(native_rows()[:70],IDENTITY)
	def test_scope_change_restarts(self):
		rows=native_rows();rows[50]['backend']='2'
		with self.assertRaises(s.pm.Missing):s.native_window(rows,IDENTITY)
	def test_missing_frame_restarts(self):
		rows=native_rows();del rows[50]
		with self.assertRaises(s.pm.Missing):s.native_window(rows,IDENTITY)
	def test_actual_direct_dry_raster_replaces_missing_offscreen_owner(self):
		rows = native_rows()
		dry_identity = dict(IDENTITY, waterEnabled=False)
		for row in rows:
			row.update(sourceTarget='0', directToPresentation=True, rasterTarget=row['presentationTarget'],
			           waterEnabled=False, waterRecorded=False, waterTriangles='0')
		self.assertEqual(len(s.native_window(rows, dry_identity)[0]), 60)
		rows[50]['rasterTarget'] = '9'
		with self.assertRaises(s.pm.Missing):
			s.native_window(rows, dry_identity)
	def test_native_stream_pin_covers_rows_outside_timing_scope(self):
		with tempfile.TemporaryDirectory(prefix='mock-water-native-') as directory:
			path = Path(directory)/'stderr.log'
			encoded = b'WATER_NATIVE {"schemaVersion":1,"kind":"view-admitted"}\n'
			new_row = native_rows()[0]
			encoded += ('WATER_NATIVE ' + json.dumps(new_row) + '\n').encode()
			path.write_bytes(encoded)
			self.assertEqual(s.read_native_trace(path, s.pm.digest(encoded)), [new_row])
			with self.assertRaises(s.pm.Rejected):
				s.read_native_trace(path, s.pm.digest(encoded[1:]))
			path.write_bytes(encoded[:-1])
			with self.assertRaises(s.pm.Rejected):
				s.read_native_trace(path, s.pm.digest(encoded[:-1]))
	def test_busy_restarts(self):
		rows=native_rows();rows[50]['pendingGpuUploads']='1'
		with self.assertRaises(s.pm.Missing):s.native_window(rows,IDENTITY)
	def test_gpu_owner_and_tick_cost(self):
		rows=native_rows();selected,_=s.native_window(rows,IDENTITY);cost=s.gpu_cost(gpu_rows(rows),selected,True)
		self.assertEqual(cost['samples'],60);self.assertEqual(cost['p95Ms'],1)
	def test_gpu_missing_is_unverified(self):
		selected,_=s.native_window(native_rows(),IDENTITY)
		with self.assertRaises(s.pm.Missing):s.gpu_cost([],selected,True)
	def test_duplicate_gpu_rejected(self):
		selected,_=s.native_window(native_rows(),IDENTITY);rows=gpu_rows(selected)
		with self.assertRaises(s.pm.Rejected):s.gpu_cost(rows+rows,selected,True)
	def test_duration_cannot_disagree_with_ticks(self):
		selected,_=s.native_window(native_rows(),IDENTITY);rows=gpu_rows(selected);rows[0]['durationMs']=2
		with self.assertRaises(s.pm.Rejected):s.gpu_cost(rows,selected,True)
	def test_unrelated_generation_not_assumed(self):
		selected,_=s.native_window(native_rows(),IDENTITY);del selected[0]['waterTimingTargetGeneration']
		with self.assertRaises(s.pm.Missing):s.gpu_cost(gpu_rows(selected),selected,True)
	def test_dry_does_not_invent_zero_cost(self):
		selected=native_rows()[:2];cost=s.gpu_cost([],selected,False)
		self.assertIsNone(cost['p95Ms']);self.assertEqual(cost['status'],'ObservedNoSurfaceQueryOrDraw')
		with self.assertRaises(s.pm.Rejected):s.gpu_cost(gpu_rows(selected),selected,False)
	def test_observed_subset_never_complete_acceptance(self):
		rows=native_rows();result=s.score(rows+gpu_rows(rows),IDENTITY)
		self.assertEqual(result['status'],'Unverified');self.assertFalse(result['actualNativePhaseQualified'])
		self.assertIsNone(result['cpuWaterCost']);self.assertIsNone(result['allWaterGpuCost']);self.assertIsNone(result['physicalAllocationBytes'])
	def test_record_cpu_range_is_independent(self):
		selected=native_rows()[:2]
		for row in selected:row.update(surfaceRecordCpuBeginQpc='100',surfaceRecordCpuEndQpc='10100',qpcFrequency='10000000',presentBeginQpc='11000')
		cost=s.record_cpu_cost(selected,True);self.assertEqual(cost['p95Ms'],1)
		selected[0]['surfaceRecordCpuEndQpc']='12000'
		with self.assertRaises(s.pm.Rejected):s.record_cpu_cost(selected,True)
	def test_missing_cpu_range_cannot_be_zero(self):
		with self.assertRaises(s.pm.Missing):s.record_cpu_cost(native_rows()[:2],True)
	def test_dry_module_ledger_is_not_physical_bytes(self):
		rows=native_rows()[:2]
		for row in rows:row.update(waterPassActivity=dict(prepareCalls=[0]*7,liveOwners=[0]*7,meshCommandsIssued='0',computeCommandsIssued='0'),waterTargetOwners=dict(staging=False,effects=False,history=False))
		self.assertEqual(s.pass_elision(rows,False)['status'],'ObservedDryWaterPassElision')
		rows[0]['waterPassActivity']['prepareCalls'][3]=1
		with self.assertRaises(s.pm.Rejected):s.pass_elision(rows,False)
	def test_auxiliary_elision_rejects_attempt_before_measurement(self):
		rows = native_rows()[:2]
		for row in rows:
			row['waterAuxActivity'] = dict(prepareCalls=[0]*6, liveOwners=[0]*5, recordCalls=[0]*5,
			                               meshCommandsIssued='0', computeCommandsIssued='0', imageCopiesIssued='0')
		cost = s.auxiliary_elision(rows, False)
		self.assertEqual(cost['status'], 'ObservedDryAuxiliaryWaterElision')
		self.assertIsNone(cost['physicalAllocationBytes'])
		rows[-1]['waterAuxActivity']['prepareCalls'][2] = 1
		with self.assertRaises(s.pm.Rejected):
			s.auxiliary_elision(rows, False)
	def test_absent_auxiliary_ledger_is_not_a_dry_zero(self):
		with self.assertRaises(s.pm.Missing):
			s.auxiliary_elision(native_rows()[:2], False)
	def test_exact_cpu_preparation_without_summing(self):
		native=native_rows()[:2];rows=[]
		for n in native:
			for stage in ('SharedContactVisual','WaterView'):
				r={k:n[k] for k in ('frame','renderer','backend','sceneGeneration')};r.update(IDENTITY)
				r.update(kind='water-performance-cpu-prepared',stage=stage,receiptSchema='water-cpu-preparation-v1',proofScope='CpuPreparationOnly',clock='steady_clock_nanoseconds',sourceTargetAvailable=False,sourceTarget=None,view=None if stage=='SharedContactVisual' else n['view'],settingsRevision=None if stage=='SharedContactVisual' else n['settingsRevision'],measurementStatus='Measured',executed=True,beginNs='100',endNs='1000100',durationNs='1000000');rows.append(r)
		result=s.preparation_cpu_cost(rows,native,IDENTITY)
		self.assertIsNone(result['combinedP95Ms']);self.assertEqual(result['stages']['WaterView']['measuredOnlyP95Ms'],1)
		rows[1]['settingsRevision']='99'
		with self.assertRaises(s.pm.Missing):s.preparation_cpu_cost(rows,native,IDENTITY)
	def test_qpc_window_requires_actual_full_span(self):
		rows=native_rows();epoch=10**16;frequency=10_000_000
		for i,r in enumerate(rows):
			r.update(qpcFrequency=str(frequency),presentBeginQpc=str(epoch+(i+1)*frequency),presentEndQpc=str(epoch+(i+1)*frequency+100),completionQpc=str(epoch+(i+1)*frequency+200))
		display=dict(window=dict(basis='AbsoluteQPCMilliseconds',beginMs=str((s.Decimal(epoch)+31*frequency)*1000/frequency),endMs=str((s.Decimal(epoch)+91*frequency)*1000/frequency)))
		with tempfile.TemporaryDirectory(prefix='mock-water-qpc-') as d:
			p=Path(d)/'capture.json';p.write_text(json.dumps(dict(IDENTITY,arguments=['--qpc_time'])))
			sha=s.pm.digest(p.read_bytes())
			with patch.object(s.pm,'inspect_capture',return_value=display):
				selected,window=s.qpc_window(p,sha,rows,IDENTITY);self.assertTrue(window['displayLinked']);self.assertGreater(len(selected),50)
				with self.assertRaises(s.pm.Missing):s.qpc_window(p,sha,rows[40:70],IDENTITY)
				broken=copy.deepcopy(rows);del broken[50]
				with self.assertRaises(s.pm.Rejected):s.qpc_window(p,sha,broken,IDENTITY)
	def test_uint64_preserves_long_uptime(self):
		rows=native_rows();offset=10**17
		for row in rows:
			for key in ('monotonicPresentNs','monotonicCompletionNs','residencyReadySinceNs'):row[key]=str(int(row[key])+offset)
		selected,_=s.native_window(rows,IDENTITY);self.assertEqual(len(selected),60)

if __name__=='__main__':unittest.main()
