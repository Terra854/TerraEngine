"""Strict optional PresentMon v2 display evidence; no ETW execution."""
import argparse,csv,hashlib,io,json,math,re,statistics
from decimal import Decimal,InvalidOperation
from pathlib import Path
HEADER=['Application','ProcessID','SwapChainAddress','PresentRuntime','SyncInterval','PresentFlags','AllowsTearing','PresentMode','FrameType','CPUStartTime','FrameTime','CPUBusy','CPUWait','DisplayLatency','DisplayedTime','AnimationError']
HEADER241=HEADER+['AnimationTime','MsFlipDelay','EtwBufferFillPct','EtwBuffersInUse','EtwTotalBuffers','EtwEventsLost','EtwBuffersLost']
HEADER241QPC=HEADER241.copy();HEADER241QPC[9]='CPUStartQPC'
PROFILES={'405e49dbb2b13a0a495224d0e4c7e680da3850aabda08c70b0011d86da78e520':'FrameView-v2.2','d74183e7ae630f72cd3690be0373ecbfdc6cbb86578148aab8fa2a7166068f34':'Official2.4.1-v2'}
MODES={'Hardware: Legacy Flip','Hardware: Legacy Copy to front buffer','Hardware: Independent Flip','Composed: Flip','Hardware Composed: Independent Flip','Composed: Copy with GPU GDI','Composed: Copy with CPU GDI'}
SCHEMA='water-presentmon-display-v1'
LIMIT=134217728
class Rejected(ValueError):pass
class Missing(ValueError):pass
def need(v,why):
	if not v:raise Rejected(why)
def decimal(v,negative=False):
	need(isinstance(v,str) and re.fullmatch(r'-?[0-9]+(?:\.[0-9]{1,4})?',v),'Invalid/unassigned v2 scalar')
	n=Decimal(v);need(n.is_finite() and (negative or n>=0),'Invalid scalar sign');return n
def read_bytes(path):
	with Path(path).open('rb') as source:data=source.read(LIMIT+1)
	need(len(data)<=LIMIT,'Artifact budget exceeded');return data
def digest(data):return hashlib.sha256(data).hexdigest()
def p95(values):
	need(bool(values),'No display samples');return sorted(values)[(95*len(values)+99)//100-1]

def check_recorder_log(text):
	# PresentMon prints this generic notice for non-elevated capture. Our
	# separate checks still require the exact launched PID, known executable,
	# complete display timestamps and zero lost events on every captured row.
	privilege_notice = ("warning: presentmon requires elevated privilege in order to query processes that are "
	                    "short-running or started on another account. without it, those processes will be "
	                    "listed as '<unknown>' and they can't be targeted by --process_name nor trigger "
	                    "--terminate_on_proc_exit.")
	other = ' '.join(text.lower().split()).replace(privilege_notice, '')
	need(not re.search(r'\b(?:error|failed|lost|warning)\b',other),'Recorder reported error/lost events')

def score_csv(data,pid,application,expected_profile=None,qpc_frequency=None):
	# This exact minimal v2 profile comes from official v2.2 CsvOutput.cpp.
	reader=csv.reader(io.StringIO(data.decode('utf-8-sig')),strict=True)
	try:header=next(reader)
	except StopIteration:raise Missing('No PresentMon CSV header')
	profile='FrameView-v2.2' if header==HEADER else 'Official2.4.1-v2' if header in (HEADER241,HEADER241QPC) else None
	qpc=header==HEADER241QPC
	if qpc:
		if qpc_frequency is None:raise Missing('Raw QPC CSV requires actual QPC frequency')
		need(type(qpc_frequency) is int and 0<qpc_frequency<2**64,'Invalid QPC frequency')
	need(profile is not None and (expected_profile is None or profile==expected_profile),'Unknown/mismatched CSV header/profile; no metric substitution')
	frames=[];swapchains=set();configs=set();last_start=None;last_end=None;last_cpu=None
	for row in reader:
		need(len(row)==len(header),'Malformed/short CSV row');r=dict(zip(header,row))
		if profile=='Official2.4.1-v2':
			for key in ['AnimationTime','MsFlipDelay']:
				if r[key]!='NA':decimal(r[key],True)
			need(decimal(r['EtwBufferFillPct'])<=100,'ETW buffer percentage invalid')
			for key in ['EtwBuffersInUse','EtwTotalBuffers','EtwEventsLost','EtwBuffersLost']:need(r[key].isdigit(),'Unassigned ETW status')
			if int(r['EtwTotalBuffers'])==0:raise Missing('ETW status not initialized')
			need(int(r['EtwBuffersInUse'])<=int(r['EtwTotalBuffers']) and int(r['EtwEventsLost'])==0 and int(r['EtwBuffersLost'])==0,'ETW event/buffer loss or invalid status')
		need(r['ProcessID'].isdigit() and int(r['ProcessID'])==pid,'Foreign/unassigned process ID')
		need(r['Application'].casefold()==application.casefold(),'Foreign/unassigned application')
		need(re.fullmatch(r'0[xX][0-9a-fA-F]+',r['SwapChainAddress']) and int(r['SwapChainAddress'],16)>0,'Unknown swapchain')
		swapchains.add(int(r['SwapChainAddress'],16));need(len(swapchains)==1,'Multiple swapchains during one owned capture')
		need(r['FrameType']=='Application','Generated/repeated/unknown frame type')
		need(r['PresentMode'] in MODES and r['PresentRuntime'] in ['DXGI','D3D9','Other'],'Unknown present mode/runtime')
		need(r['AllowsTearing'] in ['0','1'] and re.fullmatch(r'-?[0-9]+',r['SyncInterval']) and r['PresentFlags'].isdigit(),'Unknown display configuration')
		configs.add((r['PresentRuntime'],r['PresentMode'],r['SyncInterval'],r['PresentFlags'],r['AllowsTearing']));need(len(configs)==1,'Present configuration changed inside capture')
		for key in ['FrameTime','CPUBusy','CPUWait']:decimal(r[key])
		# The first real ETW frame can lack an animation-error predecessor.
		# This optional metric does not establish when the frame was shown.
		if r['AnimationError']!='NA':decimal(r['AnimationError'],True)
		# Raw ticks remain Decimal throughout: no float conversion at long uptime.
		if qpc:
			need(r['CPUStartQPC'].isdigit() and 0<int(r['CPUStartQPC'])<2**64,'Invalid raw QPC')
			cpu=Decimal(r['CPUStartQPC'])*1000/qpc_frequency
		else:cpu=decimal(r['CPUStartTime'])
		start=cpu+decimal(r['DisplayLatency']);duration=decimal(r['DisplayedTime'])
		need(duration>0,'Dropped/zero/unassigned displayed frame')
		# Two separately rounded timestamps plus one rounded duration allow at
		# most0.00025ms disagreement in official four-decimal v2 output.
		if last_start is not None:
			need(start>last_start and cpu>last_cpu,'Nonmonotonic/duplicate/repeated/unassigned frame')
			need(abs(start-last_end)<=Decimal('0.0003'),'Display coverage gap/overlap; dropped or unassigned event')
		end=start+duration;frames.append((start,end,duration));last_start=start;last_end=end;last_cpu=cpu
		need(len(frames)<=1000000,'CSV frame budget exceeded')
	if len(frames)<2:raise Missing('Insufficient displayed frames')
	span=frames[-1][1]-frames[0][0]
	# Requested62s capture must genuinely cover a guarded central60s. At least
	#1s total native display coverage is reserved for uncertain ETW boundaries.
	if span<Decimal(61000):raise Missing('Short display coverage: cannot bound guarded central60000ms')
	begin=(frames[0][0]+frames[-1][1]-Decimal(60000))/2;end=begin+Decimal(60000)
	selected=[duration for start,_,duration in frames if begin<=start<end]
	need(len(selected)>=2,'Empty exact60s interval-start cohort')
	values=sorted(selected);percentile=p95(values)
	config=next(iter(configs))
	return {'status':'ObservedProvisionalDisplayIntervals' if profile=='Official2.4.1-v2' else 'Unverified','etwLossCountersQualified':profile=='Official2.4.1-v2','csvProfile':profile,'metric':'PresentMonV2.DisplayedTime','units':'milliseconds','presentedIntervalP95Ms':float(percentile),'samples':len(values),'allCsvFrames':len(frames),'swapChainAddress':hex(next(iter(swapchains))),'displayCoverageMs':float(span),'window':{'basis':'AbsoluteQPCMilliseconds' if qpc else 'RecorderRelativeMilliseconds','qpcFrequency':str(qpc_frequency) if qpc else None,'selection':'Central actual display coverage, interval starts in half-open exact60000ms cohort; full intervals are not clipped','beginMs':str(begin),'endMs':str(end),'durationMs':60000,'leadingGuardMs':str(begin-frames[0][0]),'trailingGuardMs':str(frames[-1][1]-end)},'displayConfiguration':dict(zip(['runtime','presentMode','syncInterval','presentFlags','allowsTearing'],config)),'referenceAcceptance':'Unverified: startup residency, uncapped reference configuration, native CPU/GPU/resource stages remain separate'}
def inspect_capture(path,expected_sha,qpc_frequency=None):
	data=read_bytes(path);need(digest(data)==expected_sha,'Capture receipt SHA drift');m=json.loads(data)
	need(m.get('schema')=='water-presentmon-capture-v1','Unknown recorder receipt')
	if not m.get('csv') or not Path(m['csv']['path']).is_file():raise Missing('No actual CSV from owned recorder')
	if m.get('complete') is not True or m.get('forced') is not False or m.get('timedExitObserved') is not True or type(m.get('exitCode')) is not int or m.get('exitCode')!=0:raise Missing('Recorder failed/forced/incomplete')
	need(m.get('requestedSeconds')==62 and m.get('targetMilliseconds')==60000,'Changed recording/window policy')
	need(re.fullmatch(r'TerraWater-[0-9a-f]{32}',m.get('sessionName','')),'Unqualified ETW session name')
	need(isinstance(m.get('processId'),int) and m['processId']>0 and m.get('application'),'Missing owned player identity')
	need(m.get('recorderElapsedSeconds',0)>=60,'Recorder lifetime too short')
	expected_args=['--process_id',str(m['processId']),'--output_file',m['csv']['path'],'--timed','62','--terminate_after_timed','--terminate_on_proc_exit','--session_name',m['sessionName'],'--no_console_stats','--no_track_gpu','--no_track_input','--track_frame_type']
	profile=PROFILES.get(m.get('recorder',{}).get('sha256'));need(profile is not None and m.get('profile')==profile,'Unregistered recorder/profile pin')
	if profile=='Official2.4.1-v2':expected_args+=['--v2_metrics','--track_etw_status']
	qpc='--qpc_time' in m.get('arguments',[])
	if qpc:
		need(profile=='Official2.4.1-v2','Raw QPC requires pinned official profile');expected_args+=['--qpc_time']
		frequency=m.get('qpcFrequency')
		need(type(frequency) is str and frequency.isdigit() and 0<int(frequency)<2**64,'Missing actual capture QPC frequency')
		if qpc_frequency is not None:need(qpc_frequency==int(frequency),'Native/capture QPC frequency mismatch')
		qpc_frequency=int(frequency)
	need(m.get('arguments')==expected_args,'Unreviewed recorder arguments, filtering or metric profile')
	for kind in ['recorder','csv','stdout','stderr']:
		p=m.get(kind)
		if not p or not Path(p['path']).is_file():raise Missing('Missing '+kind+' artifact')
		need(digest(read_bytes(p['path']))==p['sha256'],'Pinned '+kind+' artifact drift')
	for kind in ['stdout','stderr']:
		check_recorder_log(read_bytes(m[kind]['path']).decode('utf-8-sig'))
	result=score_csv(read_bytes(m['csv']['path']),m['processId'],m['application'],profile,qpc_frequency);need((result['window']['basis']=='AbsoluteQPCMilliseconds')==qpc,'CSV clock basis disagrees with recorder arguments');result.update({'schema':SCHEMA,'captureReceipt':{'path':str(Path(path).resolve()),'sha256':expected_sha},'csv':m['csv'],'recorder':m['recorder'],'runId':m.get('runId'),'bootId':m.get('bootId'),'runNonce':m.get('runNonce')});return result
if __name__=='__main__':
	ap=argparse.ArgumentParser();ap.add_argument('--capture',required=True);ap.add_argument('--capture-sha256',required=True);ap.add_argument('--output',required=True);ap.add_argument('--qpc-frequency',type=int);a=ap.parse_args();out=Path(a.output)
	need(not out.exists(),'Fresh display output required')
	try:result=inspect_capture(a.capture,a.capture_sha256,a.qpc_frequency)
	except (Missing,FileNotFoundError) as e:result={'schema':SCHEMA,'status':'Unverified','reason':str(e)}
	except (Rejected,ValueError,KeyError,TypeError,csv.Error,UnicodeError) as e:result={'schema':SCHEMA,'status':'RejectedEvidence','reason':str(e)}
	out.write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8');print(json.dumps(result,indent=2));raise SystemExit(0 if result['status']=='ObservedProvisionalDisplayIntervals' else 2 if result['status']=='Unverified' else 1)
