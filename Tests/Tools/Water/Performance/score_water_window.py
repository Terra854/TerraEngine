"""Offline native Water cohorts, never startup/host-clock FPS.

Usage: python score_water_window.py --trace stderr.log --trace-sha256 SHA
 --run-nonce HEX --run-id ID --boot-id HEX --startup-scene Scenes/X.terra
 --water on --output fresh.json [--capture capture.json --capture-sha256 SHA]

Existing relative-time PresentMon captures remain useful display evidence but
cannot be joined to native steady_clock. Optional new captures must use the
official pinned v2.4.1 profile plus --qpc_time and native QPC fields. Costs are
associated with frames whose actual present-call bracket is inside the window;
this does not claim GPU execution or CPUStartQPC equals that present call.
CPU cost, complete Water GPU ownership, and physical allocation elision remain
unavailable until actual producers provide those facts. No process is started.
"""
import argparse, csv, hashlib, json, math, re
from collections import defaultdict
from decimal import Decimal, ROUND_HALF_EVEN
from pathlib import Path
import presentmon_display as pm

SCHEMA = 'water-native-window-cost-v1'
SCOPE = ('renderer', 'backend', 'sceneGeneration', 'view', 'settingsRevision',
         'sourceTarget', 'presentationTarget', 'resourceRequestEpoch',
         'nativeDependencyGeneration', 'nativePipelineGeneration')
TRACE_LIMIT = 512 * 1024 * 1024
ROW_LIMIT = 2 * 1024 * 1024
TIMING_KINDS = {
	'water-performance-frame-completed', 'water-gpu-stage-completed',
	'water-performance-cpu-prepared',
}

def u64(value):
	pm.need(type(value) in (str, int) and re.fullmatch(r'[0-9]{1,20}', str(value)), 'Invalid integer owner')
	n = int(value); pm.need(0 <= n < 2**64, 'Owner overflow'); return n

def pinned(path, sha):
	data = pm.read_bytes(path); pm.need(pm.digest(data) == sha, 'Artifact SHA drift'); return data

def read_native_trace(path, expected_sha):
	# The dry path can record hundreds of completed frames each second.
	# Hash all input bytes and retain only rows needed for the measured joins.
	rows = []
	digest = hashlib.sha256()
	total = 0
	with Path(path).open('rb') as source:
		while line := source.readline(ROW_LIMIT + 1):
			total += len(line)
			pm.need(total <= TRACE_LIMIT and len(line) <= ROW_LIMIT, 'Native trace budget exceeded')
			digest.update(line)
			if not line.startswith(b'WATER_NATIVE '):
				continue
			pm.need(line.endswith(b'\n'), 'Truncated native receipt')
			row = json.loads(line[len(b'WATER_NATIVE '):])
			pm.need(type(row) is dict and row.get('schemaVersion') == 1, 'Malformed native receipt')
			if row.get('kind') in TIMING_KINDS:
				rows.append(row)
	pm.need(digest.hexdigest() == expected_sha, 'Artifact SHA drift')
	return rows

def ready(row, identity):
	pm.need(all(row.get(k) == identity[k] for k in ('runNonce', 'runId', 'bootId')), 'Foreign native identity')
	pm.need(row.get('startupScenePath') in (identity['startupScene'], 'Assets/' + identity['startupScene']), 'Foreign scene')
	pm.need(all(u64(row.get(k)) > 0 for k in SCOPE + ('frame', 'submitSerial', 'completionSerial') if k != 'sourceTarget'),
	        'Missing native owner')
	if u64(row.get('sourceTarget')) == 0:
		pm.need(not identity['waterEnabled'] and row.get('directToPresentation') is True
		        and u64(row.get('rasterTarget')) == u64(row['presentationTarget']),
		        'Missing native source or direct raster owner')
	pm.need(row.get('width') == 1920 and row.get('height') == 1080 and row.get('aaMode') == 0 and row.get('upscalingMode') == 0 and row.get('opaqueRateAttachment') is False and row.get('outputKind') == 2, 'Changed native reference tuple')
	pm.need(row.get('queuePresentResult') == 0 and u64(row['completionSerial']) >= u64(row['submitSerial']), 'Missing accepted present/fence')
	pm.need(all(row.get(k) is True for k in ('resourcesQualified', 'expectedAssetSetQualified', 'pipelinesQualified')), 'Unqualified residency')
	pm.need(all(u64(row.get(k)) == 0 for k in ('pendingAssetRequests', 'physicalAssetTasks', 'pendingGpuUploads', 'pendingPipelines')), 'Pending native work')
	pm.need(u64(row.get('expectedDrawCount')) > 0 and u64(row.get('expectedDrawCount')) == u64(row.get('actualPreparedDrawCount')), 'Incomplete prepared draw closure')
	pm.need(row.get('waterEnabled') is identity['waterEnabled'] and row.get('waterRecorded') is identity['waterEnabled'], 'Wrong Water route')
	pm.need((u64(row.get('waterTriangles')) > 0) == identity['waterEnabled'], 'Wrong Water geometry')
	return tuple(u64(row[k]) for k in SCOPE)

def native_window(rows, identity):
	# Restart on an unqualified row or changed semantic owner. Require a real
	# ready completed anchor, thirty seconds after completion, then full60s.
	cohort = []; scope = None
	for row in rows:
		if row.get('kind') != 'water-performance-frame-completed': continue
		try:
			current = ready(row, identity); present = u64(row['monotonicPresentNs']); completed = u64(row['monotonicCompletionNs']); since = u64(row['residencyReadySinceNs'])
			pm.need(present > 0 and completed >= present and 0 < since <= completed, 'Invalid native clocks')
			key = current + (since,)
			if scope != key or (cohort and (u64(row['frame']) != u64(cohort[-1]['frame']) + 1 or present <= u64(cohort[-1]['monotonicPresentNs']))): cohort = []
			scope = key; cohort.append(row)
			begin = max(u64(cohort[0]['monotonicCompletionNs']), since) + 30_000_000_000; end = begin + 60_000_000_000
			if present >= end:
				selected = [r for r in cohort if begin <= u64(r['monotonicPresentNs']) < end]
				pm.need(len(selected) >= 2, 'Empty native measured cohort')
				return selected, {'status': 'ObservedNativePresentCohort', 'basis': 'steady_clock nanoseconds; successful native present-call completion events', 'beginNs': str(begin), 'endNs': str(end), 'durationNs': '60000000000', 'displayLinked': False, 'samples': len(selected)}
		except (pm.Rejected, KeyError, TypeError): cohort = []; scope = None
	raise pm.Missing('No uninterrupted qualified30s warmup plus60s native present cohort')

def qpc_window(capture_path, sha, rows, identity):
	# Validate exact recorder artifacts/arguments before interpreting the absolute
	# QPC column. Reuse the established display parser after unit conversion.
	m = json.loads(pinned(capture_path, sha))
	pm.need(all(m.get(k) == identity[k] for k in ('runNonce', 'runId', 'bootId')), 'Foreign capture')
	if '--qpc_time' not in m.get('arguments', []): raise pm.Missing('Relative CSV time has no native cross-clock mapping')
	native = [r for r in rows if r.get('kind') == 'water-performance-frame-completed']
	freqs = {u64(r['qpcFrequency']) for r in native if r.get('qpcFrequency') is not None}
	if not freqs: raise pm.Missing('Native QPC frequency/present brackets unavailable')
	pm.need(len(freqs) == 1 and next(iter(freqs)) > 0, 'Changed QPC frequency'); frequency = next(iter(freqs))
	display = pm.inspect_capture(capture_path, sha, frequency)
	pm.need(display['window']['basis'] == 'AbsoluteQPCMilliseconds', 'Missing absolute QPC basis')
	# Rounded CSV display boundaries have sub-microsecond uncertainty. Exclude
	# native present brackets touching the conservative inward boundary instead
	# of assuming exact event correspondence or silently choosing either side.
	begin = (Decimal(display['window']['beginMs']) + Decimal('.0001')) * frequency / 1000
	end = (Decimal(display['window']['endMs']) - Decimal('.0001')) * frequency / 1000
	stamped=[r for r in native if all(r.get(k) is not None for k in ('presentBeginQpc','presentEndQpc','completionQpc','qpcFrequency'))]
	before=[i for i,r in enumerate(stamped) if u64(r['presentEndQpc'])<=begin]
	after=[i for i,r in enumerate(stamped) if u64(r['presentBeginQpc'])>=end]
	if not before or not after:raise pm.Missing('Native QPC receipts do not bracket full displayed60s')
	lo=max(before);hi=min(after)
	pm.need(lo<hi,'Nonmonotonic native QPC window')
	selected = []; scope = None; prior = None;last_qpc=None
	for row in stamped[lo:hi+1]:
		a, b, c = (u64(row[k]) for k in ('presentBeginQpc', 'presentEndQpc', 'completionQpc'))
		pm.need(0 < a <= b <= c and u64(row['qpcFrequency']) == frequency, 'Invalid QPC envelope')
		current = ready(row, identity)
		if scope is not None: pm.need(scope == current and u64(row['frame']) == prior + 1 and a>last_qpc, 'Changed/missing QPC native cohort')
		scope = current; prior = u64(row['frame']);last_qpc=b
		if a > begin and b < end: selected.append(row)
	if len(selected) < 2: raise pm.Missing('No native present brackets inside guarded displayed window')
	# Independently require native30s residency. This does not manufacture an
	# absolute timestamp anchor from Python/controller process elapsed time.
	for row in selected: pm.need(u64(row['monotonicPresentNs']) >= u64(row['residencyReadySinceNs']) + 30_000_000_000, 'Native residency warmup shorter than30s')
	return selected, {'status': 'ObservedQpcPresentationAssociatedCohort', 'displayLinked': True, 'qpcFrequency': str(frequency), 'samples': len(selected), 'display': display, 'boundaryUncertaintyMs': '.0001', 'basis': 'Actual native present-call bracket within absolute-QPC central display window; no event-per-frame correspondence claimed'}

def gpu_cost(rows, selected, water_enabled):
	frame_fields = ('frame', 'renderer', 'backend')
	stage_owner = frame_fields + ('view', 'settingsRevision', 'target', 'viewLifetime', 'command', 'queryPool')
	native_owner = frame_fields + ('waterTimingView', 'settingsRevision', 'waterTimingTargetGeneration',
	                               'waterTimingViewLifetime', 'waterTimingCommand', 'waterTimingQueryPool')
	timings = [r for r in rows if r.get('kind') == 'water-gpu-stage-completed' and r.get('effect') == 'water-surface-chain']
	if not water_enabled:
		frame_keys = {tuple(u64(r[k]) for k in frame_fields) for r in selected}
		pm.need(not any(tuple(u64(r[k]) for k in frame_fields) in frame_keys for r in timings),
		        'GPU Water work exists in disabled cohort')
		return {'status': 'ObservedNoSurfaceQueryOrDraw', 'p95Ms': None, 'scope': 'No surface aggregate query or Water geometry; not physical allocation/CPU elision proof'}
	# Index the recorded owner tuple once. Long high-FPS traces must not make
	# the acceptance tool rescan every completed query for every native frame.
	by_owner = defaultdict(list)
	for timing in timings:
		by_owner[tuple(u64(timing[k]) for k in stage_owner)].append(timing)
	values = []
	for native in selected:
		if not all(native.get(k) is not None and u64(native[k]) > 0 for k in ('waterTimingTargetGeneration', 'waterTimingCommand', 'waterTimingQueryPool')): raise pm.Missing('Exact Water timestamp target/view owner unavailable')
		matches = by_owner.get(tuple(u64(native[k]) for k in native_owner), ())
		if not matches: raise pm.Missing('Missing completed surface aggregate query for selected frame')
		pm.need(len(matches) == 1, 'Ambiguous duplicate GPU query'); r = matches[0]
		pm.need(r.get('availability') == 2 and r.get('reason') == 0 and r.get('outputKind') == 2 and all(u64(r.get(k)) > 0 for k in ('queryPool', 'command', 'submitSerial', 'completionSerial')), 'Unmeasured GPU query owner')
		pm.need(u64(r['completionSerial']) >= u64(r['submitSerial']), 'Uncompleted query')
		bits = u64(r.get('timestampValidBits')); period = r.get('timestampPeriodNs'); duration = r.get('durationMs')
		pm.need(1 <= bits <= 64 and type(period) in (float, int) and math.isfinite(period) and period > 0 and type(duration) in (float, int) and math.isfinite(duration) and duration > 0, 'Invalid GPU timing')
		ticks = (u64(r['queryEnd']) - u64(r['queryStart'])) & ((1 << bits) - 1); expected = ticks * period / 1e6
		pm.need(ticks > 0 and math.isclose(duration, expected, rel_tol=1e-6, abs_tol=1e-9), 'Query tick/duration mismatch'); values.append(duration)
	return {'status': 'ObservedCompletedSurfaceChain', 'samples': len(values), 'p95Ms': float(pm.p95(values)), 'units': 'milliseconds', 'scope': 'Opaque Water inputs through Water/contact surface chain, before rate refresh/motion; not all Water CPU/GPU ownership'}

def record_cpu_cost(selected, water_enabled):
	# These are actual command-recording ranges, not GPU query durations or
	# profiler frame totals. They do not cover asynchronous Water preparation.
	values=[]; frequency=None
	for row in selected:
		if not water_enabled and row.get('surfaceRecordCpuBeginQpc') is None and row.get('surfaceRecordCpuEndQpc') is None:continue
		if not all(row.get(k) is not None for k in ('surfaceRecordCpuBeginQpc','surfaceRecordCpuEndQpc','qpcFrequency')): raise pm.Missing('CPU Water recording range unavailable')
		a,b,f=(u64(row[k]) for k in ('surfaceRecordCpuBeginQpc','surfaceRecordCpuEndQpc','qpcFrequency'))
		if not water_enabled:
			pm.need(a==0 and b==0,'CPU Water recording exists in disabled cohort');continue
		if not a or not b: raise pm.Missing('CPU Water recording range missing for selected frame')
		pm.need(0<a<=b and f>0 and (frequency is None or frequency==f),'Invalid CPU recording QPC range')
		if row.get('presentBeginQpc') is not None:pm.need(b<=u64(row['presentBeginQpc']),'CPU recording extends past this frame present')
		frequency=f;values.append(Decimal(b-a)*1000/f)
	return {'status':'ObservedSurfaceCommandRecording' if water_enabled else 'ObservedNoSurfaceCommandRange','samples':len(values),'p95Ms':float(pm.p95(values)) if values else None,'units':'milliseconds','scope':'Water-only Vulkan recording, including inline upload preparation; excludes asynchronous Water preparation and other CPU work'}

def pass_elision(selected, water_enabled):
	# This is a deliberately scoped WaterPass-module ledger. It is not VMA byte
	# accounting, all engine Water preparation, or another subsystem's owners.
	for row in selected:
		activity=row.get('waterPassActivity');owners=row.get('waterTargetOwners')
		if not isinstance(activity,dict) or not isinstance(owners,dict):raise pm.Missing('Scoped WaterPass activity/target ledger unavailable')
		for key in ('prepareCalls','liveOwners'):
			pm.need(type(activity.get(key)) is list and len(activity[key])==7,'Unknown WaterPass ledger layout')
			for value in activity[key]:u64(value)
		for key in ('staging','effects','history'):pm.need(type(owners.get(key)) is bool,'Unknown active Water target owner')
		mesh=u64(activity.get('meshCommandsIssued'));compute=u64(activity.get('computeCommandsIssued'))
		if not water_enabled:
			pm.need(all(u64(v)==0 for k in ('prepareCalls','liveOwners') for v in activity[k]) and mesh==0 and compute==0 and not any(owners.values()),'Disabled WaterPass activity/owner exists')
		else:pm.need(owners['staging'] and mesh>0,'Enabled Water surface owner/work missing')
	return {'status':'ObservedActiveSurfaceOwner' if water_enabled else 'ObservedDryWaterPassElision','scope':'WaterPass module cumulative calls/live owners/commands and exact active target booleans only; physical allocation closure unavailable','physicalAllocationBytes':None}

def auxiliary_elision(selected, water_enabled):
	# The independent module ledger covers staging, history and stream/contact
	# resources. Positive totals count attempts, so only the dry zero case
	# proves that these allocation-capable calls were never reached.
	for row in selected:
		activity = row.get('waterAuxActivity')
		if not isinstance(activity, dict):
			raise pm.Missing('Auxiliary Water activity ledger unavailable')
		totals = []
		for key, count in (('prepareCalls', 6), ('liveOwners', 5), ('recordCalls', 5)):
			values = activity.get(key)
			pm.need(type(values) is list and len(values) == count, 'Unknown auxiliary Water ledger layout')
			totals.extend(u64(value) for value in values)
		totals.extend(u64(activity.get(key)) for key in
		              ('meshCommandsIssued', 'computeCommandsIssued', 'imageCopiesIssued'))
		if not water_enabled:
			pm.need(not any(totals), 'Disabled auxiliary Water work or owner exists')
	return {'status': 'ObservedAuxiliaryWaterSnapshot' if water_enabled else 'ObservedDryAuxiliaryWaterElision',
	        'scope': 'Staging, history, stream and contact factories, owners and recorded commands',
	        'physicalAllocationBytes': None}

def preparation_cpu_cost(rows, selected, identity):
	frame_fields = ('frame', 'renderer', 'backend', 'sceneGeneration')
	stages = ('SharedContactVisual', 'WaterView')
	index = defaultdict(list)
	for row in rows:
		stage = row.get('stage')
		if row.get('kind') != 'water-performance-cpu-prepared' or stage not in stages:
			continue
		fields = frame_fields if stage == 'SharedContactVisual' else frame_fields + ('view', 'settingsRevision')
		index[(stage, *[u64(row[k]) for k in fields])].append(row)
	result={}
	for stage in stages:
		fields = frame_fields if stage == 'SharedContactVisual' else frame_fields + ('view', 'settingsRevision')
		values=[];elided=0
		for native in selected:
			matches = index.get((stage, *[u64(native[k]) for k in fields]), ())
			if not matches:raise pm.Missing('CPU preparation row unavailable: '+stage)
			pm.need(len(matches)==1,'Ambiguous CPU preparation row');r=matches[0]
			pm.need(all(r.get(k)==identity[k] for k in ('runNonce','runId','bootId')) and r.get('receiptSchema')=='water-cpu-preparation-v1' and r.get('proofScope')=='CpuPreparationOnly' and r.get('clock')=='steady_clock_nanoseconds','Foreign CPU preparation scope')
			pm.need(r.get('sourceTargetAvailable') is False and r.get('sourceTarget') is None,'Invented CPU native target')
			if stage=='SharedContactVisual':pm.need(r.get('view') is None and r.get('settingsRevision') is None,'Shared preparation charged per view')
			if r.get('measurementStatus')=='Elided':
				pm.need(r.get('executed') is False and all(r.get(k) is None for k in ('durationNs','beginNs','endNs')),'Elided CPU row contains cost');elided+=1;continue
			if r.get('measurementStatus')!='Measured':raise pm.Missing('Incomplete CPU preparation range: '+stage)
			a,b,n=(u64(r.get(k)) for k in ('beginNs','endNs','durationNs'))
			pm.need(r.get('executed') is True and 0<a<=b<=u64(native['monotonicPresentNs']) and b-a==n,'Invalid CPU preparation interval')
			values.append(Decimal(n)/1_000_000)
		result[stage]={'status':'ObservedCpuPreparation','measuredSamples':len(values),'elidedSamples':elided,'measuredOnlyP95Ms':float(pm.p95(values)) if values else None,'scope':'Once per publication' if stage=='SharedContactVisual' else 'Exact displayed view/settings; native target unavailable at sealing'}
	return {'stages':result,'combinedP95Ms':None,'scope':'Independent CPU function ranges; neither sums overlaps nor claims complete Water CPU cost'}

def score(rows, identity, capture=None):
	out = {'schema': SCHEMA, **identity, 'status': 'Unverified', 'actualNativePhaseQualified': False, 'cpuWaterCost': None, 'allWaterGpuCost': None, 'physicalAllocationBytes': None, 'nativeWindow': None, 'surfaceChainGpuCost': None, 'surfaceRecordCpuCost': None, 'cpuPreparationCost': None, 'waterPassElision': None, 'auxiliaryElision': None, 'missing': ['Complete CPU Water preparation/recording costs', 'Complete Water ownership/allocation elision ledger', 'All Water GPU stage coverage', 'Paired reference acceptance']}
	try:
		selected, window = qpc_window(*capture, rows, identity) if capture else native_window(rows, identity)
		out['nativeWindow'] = window; out['selectedFrames'] = [str(u64(r['frame'])) for r in selected]
		out['actualNativePhaseQualified'] = window['displayLinked']
		try: out['surfaceChainGpuCost'] = gpu_cost(rows, selected, identity['waterEnabled'])
		except pm.Missing as e: out['missing'].append(str(e))
		try: out['surfaceRecordCpuCost'] = record_cpu_cost(selected, identity['waterEnabled'])
		except pm.Missing as e: out['missing'].append(str(e))
		try: out['waterPassElision'] = pass_elision(selected, identity['waterEnabled'])
		except pm.Missing as e: out['missing'].append(str(e))
		try: out['auxiliaryElision'] = auxiliary_elision(selected, identity['waterEnabled'])
		except pm.Missing as e: out['missing'].append(str(e))
		try: out['cpuPreparationCost'] = preparation_cpu_cost(rows, selected, identity)
		except pm.Missing as e: out['missing'].append(str(e))
	except pm.Missing as e: out['missing'].append(str(e))
	return out

if __name__ == '__main__':
	p = argparse.ArgumentParser(); p.add_argument('--trace', required=True); p.add_argument('--trace-sha256', required=True)
	for name in ('run-nonce', 'run-id', 'boot-id', 'startup-scene', 'output'): p.add_argument('--' + name, required=True)
	p.add_argument('--water', choices=('on', 'off'), required=True); p.add_argument('--capture'); p.add_argument('--capture-sha256'); a = p.parse_args()
	pm.need(not Path(a.output).exists(), 'Fresh output required')
	try:
		pm.need(bool(a.capture) == bool(a.capture_sha256), 'Capture pin required')
		identity = {'runNonce': a.run_nonce, 'runId': a.run_id, 'bootId': a.boot_id, 'startupScene': a.startup_scene, 'waterEnabled': a.water == 'on'}
		result = score(read_native_trace(a.trace, a.trace_sha256), identity,
		               (a.capture, a.capture_sha256) if a.capture else None)
	except (pm.Rejected, ValueError, KeyError, TypeError, csv.Error) as e: result = {'schema': SCHEMA, 'status': 'RejectedEvidence', 'reason': str(e)}
	except (FileNotFoundError, pm.Missing) as e: result = {'schema': SCHEMA, 'status': 'Unverified', 'reason': str(e)}
	result['inputArtifacts']={'trace':{'path':str(Path(a.trace).resolve()),'sha256':a.trace_sha256},'capture':{'path':str(Path(a.capture).resolve()),'sha256':a.capture_sha256} if a.capture else None,'scorerSha256':pm.digest(Path(__file__).read_bytes())}
	Path(a.output).write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8'); print(json.dumps(result, indent=2)); raise SystemExit(1 if result['status'] == 'RejectedEvidence' else 2)
