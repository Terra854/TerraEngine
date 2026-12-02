"""Mock CSV numerical/negative checks only; never executes recorder/ETW."""
import csv,io,copy,importlib.util,tempfile,json,hashlib
from decimal import Decimal
from pathlib import Path
p=Path(__file__).with_name('presentmon_display.py');sp=importlib.util.spec_from_file_location('pm',p);m=importlib.util.module_from_spec(sp);sp.loader.exec_module(m)
def mock(rows=6200):
	return [['Player.exe','1234','0x123','Other','0','0','1','Hardware: Independent Flip','Application',f'{i*10}.0000','10.0000','5.0000','5.0000','1.0000','10.0000','0.0000'] for i in range(rows)]
def encoded(rows,header=None):
	stream=io.StringIO(newline='');w=csv.writer(stream);w.writerow(header or m.HEADER);w.writerows(rows);return stream.getvalue().encode()
checks=0
def check(v):
	global checks;checks+=1;assert v
rows=mock();r=m.score_csv(encoded(rows),1234,'Player.exe');check(r['presentedIntervalP95Ms']==10);check(r['window']['durationMs']==60000);check(r['samples']==6000);check(Decimal(r['window']['endMs'])-Decimal(r['window']['beginMs'])==60000)
# Direct nearest-rank check independent of the production scorer implementation.
check(m.p95(list(range(1,101)))==95);check(m.p95([1,2])==2);check(m.p95([2,1])==2)
for key,value in [('ProcessID','4321'),('SwapChainAddress','0x999'),('DisplayedTime','NA'),('DisplayedTime','0'),('DisplayedTime','-1'),('DisplayedTime','NaN'),('FrameType','Unknown'),('FrameType','AMD_AFMF'),('CPUStartTime','-20'),('DisplayLatency','NA'),('PresentMode','Other')]:
	bad=copy.deepcopy(rows);bad[100][m.HEADER.index(key)]=value
	try:m.score_csv(encoded(bad),1234,'Player.exe');check(False)
	except m.Rejected:check(True)
for bad in [mock(100),mock(6000)]:
	try:m.score_csv(encoded(bad),1234,'Player.exe');check(False)
	except m.Missing:check(True)
bad=copy.deepcopy(rows);bad[100][9]=bad[99][9]
try:m.score_csv(encoded(bad),1234,'Player.exe');check(False)
except m.Rejected:check(True)
bad=copy.deepcopy(rows);bad.pop(100)
try:m.score_csv(encoded(bad),1234,'Player.exe');check(False)
except m.Rejected:check(True)
try:m.score_csv(encoded(rows,m.HEADER+['UnknownColumn']),1234,'Player.exe');check(False)
except m.Rejected:check(True)
try:m.score_csv(b'',1234,'Player.exe');check(False)
except m.Missing:check(True)
official=[row+['0.0000','0.0000','1.0','1','64','0','0'] for row in rows]
result=m.score_csv(encoded(official,m.HEADER241),1234,'Player.exe','Official2.4.1-v2');check(result['status']=='ObservedProvisionalDisplayIntervals');check(result['etwLossCountersQualified']);check(result['presentedIntervalP95Ms']==10)
for field in ['EtwEventsLost','EtwBuffersLost']:
	bad=copy.deepcopy(official);bad[100][m.HEADER241.index(field)]='1'
	try:m.score_csv(encoded(bad,m.HEADER241),1234,'Player.exe','Official2.4.1-v2');check(False)
	except m.Rejected:check(True)
bad=copy.deepcopy(official);bad[0][m.HEADER241.index('EtwTotalBuffers')]='0'
try:m.score_csv(encoded(bad,m.HEADER241),1234,'Player.exe','Official2.4.1-v2');check(False)
except m.Missing:check(True)
check(m.score_csv(encoded(rows),1234,'Player.exe')['status']=='Unverified')
with tempfile.TemporaryDirectory(prefix='mock-no-csv-') as directory:
	path=Path(directory)/'capture.json';data=json.dumps({'schema':'water-presentmon-capture-v1','complete':False,'forced':False,'exitCode':0,'timedExitObserved':True,'csv':None}).encode();path.write_bytes(data)
	try:m.inspect_capture(path,hashlib.sha256(data).hexdigest());check(False)
	except m.Missing:check(True)
bad=copy.deepcopy(rows);bad[100][9]=bad[99][9];bad[100][13]='11.0000'
try:m.score_csv(encoded(bad),1234,'Player.exe');check(False)
except m.Rejected:check(True)
print(f'PASS {checks} mock CSV checks; no native/ETW/display evidence generated')

# Mock raw-QPC CSV at long uptime; ticks are exact integers beyond double's
# exact integer range. Absolute display times must remain Decimal throughout.
frequency=10_000_000;epoch=10_000_000_000_000_001
qpc=copy.deepcopy(official)
for i,row in enumerate(qpc):row[9]=str(epoch+i*100_000)
result=m.score_csv(encoded(qpc,m.HEADER241QPC),1234,'Player.exe','Official2.4.1-v2',frequency)
check(result['window']['basis']=='AbsoluteQPCMilliseconds');check(result['presentedIntervalP95Ms']==10)
check(Decimal(result['window']['endMs'])-Decimal(result['window']['beginMs'])==60000)
check(Decimal(result['window']['beginMs'])>Decimal(epoch)*1000/frequency)
for freq in [None,0,True]:
 try:m.score_csv(encoded(qpc,m.HEADER241QPC),1234,'Player.exe','Official2.4.1-v2',freq);check(False)
 except (m.Missing,m.Rejected):check(True)
bad=copy.deepcopy(qpc);bad[100][9]='18446744073709551616'
try:m.score_csv(encoded(bad,m.HEADER241QPC),1234,'Player.exe','Official2.4.1-v2',frequency);check(False)
except m.Rejected:check(True)
optional=copy.deepcopy(qpc);optional[0][m.HEADER241QPC.index('AnimationError')]='NA'
check(m.score_csv(encoded(optional,m.HEADER241QPC),1234,'Player.exe','Official2.4.1-v2',frequency)['presentedIntervalP95Ms']==10)
notice="""warning: PresentMon requires elevated privilege in order to query processes that are
         short-running or started on another account.  Without it, those processes will
         be listed as '<unknown>' and they can't be targeted by --process_name nor trigger
         --terminate_on_proc_exit."""
m.check_recorder_log(notice);check(True)
try:m.check_recorder_log(notice+"\nwarning: recorder lost events");check(False)
except m.Rejected:check(True)
print(f'PASS {checks} total mock CSV checks including raw QPC; no ETW execution')
