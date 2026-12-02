#requires -Version 7.4
# CPU contract tests with synthetic receipts and real temporary byte artifacts.
# Passing these checks is not installed-native rendering or quality acceptance.
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
Import-Module (Join-Path $PSScriptRoot 'WaterTemporalReplay.psm1') -Force
$files=Join-Path $PSScriptRoot 'WaterProbeFiles.psm1';$checks=0
function Check($ok,$why){if(!$ok){throw $why};$script:checks++}
function Clone($v){ConvertTo-Json -InputObject $v -Depth 90|ConvertFrom-Json -AsHashtable}
$root=Join-Path ([IO.Path]::GetTempPath()) ('WaterTemporalContract-'+[guid]::NewGuid().ToString('N'));$null=[IO.Directory]::CreateDirectory($root)
try {
	$source='e3000000000000000000000000000002';$event=@{sourceId=$source;objectGeneration='3';componentGeneration='6';worldId='1';worldGeneration='1';physicsFrameId='1';physicsFrameGeneration='1';epoch='2';providerTick='10';sequence='1';kind=0}
	function Frame($number,$previous,$role,$phase){
		$name="color-$number.rgba8";$bytes=[byte[]]@(128,128,128,255,128,128,128,255,128,128,128,255,128,128,128,255);[IO.File]::WriteAllBytes((Join-Path $root $name),$bytes)
		$scope=@{project='1';play='2';renderer='3';backend='4';cameraId=('b'*32);viewLifetime='9';referenceViewId='2';settingsRevision='7';waterTick='10'}
		$color=@{frame=$number;renderer=3;backend=4;publicationIndex=0;settingsRevision=7;presentationTarget=8;frameSlot=0;coveringFenceEpoch=11;readbackSerial=12;width=2;height=2;encoding=1;path=$name}
		return @{root=$root;grade='ObservedNativeEventFrameSubset';role=$role;eventKind='Wake';sourceId=$source;scope=$scope;pairKey=$phase;cameraPhaseKey=$phase;eventKeys=@('exact');color=$color;artifact=@{path=$name;sha256=(Get-FileHash (Join-Path $root $name)).Hash.ToLowerInvariant()};proof=@{temporalRecordingId=1001;temporalPreviousFrameId=$previous;cameraLocal=@(0,0,0);referenceCell=@(0,0,0);referenceOffsetMetres=@(0,4.5,8);viewMatrixColumnMajor=@(1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1);projectionMatrixColumnMajor=@(1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1)};completion=@{sceneGeneration=5};admission=@{frame=$number;renderer=3;backend=4;view=2;sourceTarget=8;waterRevision=20;waterEpoch=2;waterTick=10;internalWidth=2;internalHeight=2;samples=1;waterCurrentOnly=($role -ceq 'CurrentOnly');waterHistoryFallbackReason=$(if($role -ceq 'CurrentOnly'){'CurrentOnlyReference'}else{''})}}
	}
	function Region($frame,[uint32[]]$words,$suffix){
		$name="mask-$suffix.u32";$bytes=[byte[]]::new($words.Length*4);[Buffer]::BlockCopy($words,0,$bytes,0,$bytes.Length);[IO.File]::WriteAllBytes((Join-Path $root $name),$bytes)
		$m=@{schemaVersion=1;kind='water-event-coverage-completed';eventScoped=$true;surfaceIncluded=$false;eventKind='Wake';eventKey=$event;sourceId=$source;sceneGeneration=5;view=2;sourceTarget=8;waterRevision=20;waterEpoch=2;waterTick=10;classBits=1024;normalized=$true;currentLaneMask=15;priorLaneMask=240;samples=1;format='R32_UINT_LE';width=2;height=2;internalExtent=@(2,2);outputExtent=@(2,2);currentJitterUV=@(0.0,0.0);previousJitterUV=@(0.0,0.0);temporalRecordingId=1001;temporalPreviousFrameId=$frame.proof.temporalPreviousFrameId;path=$name;bytes=$bytes.Length;sha256=(Get-FileHash (Join-Path $root $name)).Hash.ToLowerInvariant();currentPixels=0;priorPixels=0;vacatedPixels=0;colorReadbackSerial=12}
		foreach($k in @('frame','renderer','backend','publicationIndex','settingsRevision','presentationTarget','frameSlot','coveringFenceEpoch')){$m[$k]=$frame.color[$k]}
		foreach($w in $words){$c=$w -band 15;$p=($w -shr 4) -band 15;if($c){$m.currentPixels++};if($p){$m.priorPixels++};if($p -band (15 -bxor $c)){$m.vacatedPixels++}}
		return $m
	}
	$f=Frame 101 100 Candidate phase1;$m=Region $f @([uint32]0xc0000410L,[uint32]0x90000401L,0,[uint32]0x80000411L) initial
	$r=Get-WaterTemporalEventRegion $f $m Wake $files
	Check ($r.grade -ceq 'ObservedNativeEventRegion' -and ($r.current -join ',') -ceq '1,3' -and ($r.prior -join ',') -ceq '0,3' -and ($r.vacated -join ',') -ceq '0') ('Actual 2x2 footprint contract failed '+($r|ConvertTo-Json -Depth 4))
	foreach($key in @('frame','renderer','backend','settingsRevision','sourceTarget','waterTick','colorReadbackSerial','coveringFenceEpoch','temporalRecordingId','classBits','samples','currentPixels')){$bad=Clone $m;$bad[$key]=999;$r=Get-WaterTemporalEventRegion $f $bad Wake $files;Check ($r.grade -ceq 'Failed') ('Wrong mask scope/count accepted '+$key)}
	$f4=Clone $f;$f4.admission.samples=4;$m4=Region $f4 @([uint32]0xe0000480L,0,0,0) lane3;$m4.samples=4
	$r4=Get-WaterTemporalEventRegion $f4 $m4 Wake $files;Check ($r4.grade -ceq 'ObservedNativeEventRegion' -and ($r4.vacated -join ',') -ceq '0') 'Physical sample3 prior coverage was dropped'
	$m4.samples=1;$f4.admission.samples=1;Check ((Get-WaterTemporalEventRegion $f4 $m4 Wake $files).grade -ceq 'Failed') 'Impossible sample lane accepted in sample1'
	$bad=Clone $m;$bad.surfaceIncluded=$true;Check ((Get-WaterTemporalEventRegion $f $bad Wake $files).grade -ceq 'Unverified') 'Combined surface mask accepted'
	$bad=Clone $m;$bad.currentJitterUV=@();Check ((Get-WaterTemporalEventRegion $f $bad Wake $files).grade -ceq 'Unverified') 'Missing jitter assumed zero'
	$bad=Clone $m;$bad.sha256=('0'*64);Check ((Get-WaterTemporalEventRegion $f $bad Wake $files).grade -ceq 'Failed') 'Wrong mask bytes accepted'
	Check ((Get-WaterTemporalEventRegion $f $m Crest $files).grade -ceq 'Unverified') 'Wake relabelled Crest'
	# Exact producer classes: source impacts are Stream|Splash, not Contact-only.
	foreach($case in @(@{kind='Wake';family='Wake';bits=1024},@{kind='SplashEntry';family='Splash';bits=2048},@{kind='SplashExit';family='Splash';bits=2048},@{kind='SplashUnclassified';family='Splash';bits=2048},@{kind='Pour';family='Pour';bits=4096},@{kind='PourSplash';family='Pour';bits=6144})){
		$words=[uint32[]]@([uint32](0xc0000010L -bor $case.bits),[uint32](0x90000001L -bor $case.bits),0,[uint32](0x80000011L -bor $case.bits));$typed=Region $f $words ('class-'+$case.kind);$typed.eventKind=$case.kind;$typed.classBits=$case.bits
		Check ((Get-WaterTemporalEventRegion $f $typed $case.family $files).grade -ceq 'ObservedNativeEventRegion') ('Exact native class rejected '+$case.kind)
		if($case.kind -ceq 'PourSplash'){$typed.classBits=2048;Check ((Get-WaterTemporalEventRegion $f $typed Pour $files).grade -ceq 'Failed') 'PourSplash stripped Stream provenance accepted';$typed.classBits=4096;Check ((Get-WaterTemporalEventRegion $f $typed Pour $files).grade -ceq 'Failed') 'PourSplash stripped Splash provenance accepted'}
	}

	$c=@();$ref=@();$settled=@()
	for($i=0;$i -lt 3;$i++){
		$frame=Frame (101+$i) (100+$i) Candidate "phase$i";$reference=Frame (201+$i) (200+$i) CurrentOnly "phase$i";$quiet=Frame (301+$i) (300+$i) Settled "phase$i"
		$words=if($i -eq 0){[uint32[]]@([uint32]0xc0000410L,0,0,0)}else{[uint32[]]@(0,0,0,0)}
		$mask=Region $frame $words "c$i";$frame.region=Get-WaterTemporalEventRegion $frame $mask Wake $files
		$mask=Region $reference $words "r$i";$reference.region=Get-WaterTemporalEventRegion $reference $mask Wake $files
		$mask=Region $quiet @(0,0,0,0) "s$i";$quiet.region=Get-WaterTemporalEventRegion $quiet $mask Wake $files
		$c+=,$frame;$ref+=,$reference;$settled+=,$quiet
	}
	$score=Measure-WaterTemporalRecovery $c $ref $settled $files
	Check ($score.grade -ceq 'ObservedEventRecovery' -and $score.pixelCriterionSatisfied -and $score.recoveredAtAcceptedView -eq 1) ('Exact fixed recovery contract failed '+($score|ConvertTo-Json -Depth 5))
	$bad=Clone $c;$bad[1].proof.temporalPreviousFrameId=99;Check ((Measure-WaterTemporalRecovery $bad $ref $settled $files).grade -ceq 'Failed') 'Skipped accepted predecessor relabelled consecutive'
	$bad=Clone $c;$bad[1].proof.cameraLocal[0]=1;Check ((Measure-WaterTemporalRecovery $bad $ref $settled $files).grade -ceq 'Unverified') 'Stale screen mask accepted for moving camera'
	$bad=Clone $ref;$bad[1].cameraPhaseKey='different';Check ((Measure-WaterTemporalRecovery $c $bad $settled $files).grade -ceq 'Failed') 'Wrong reference phase accepted'
	$bad=Clone $settled;$bad[1].region.current=@(0);Check ((Measure-WaterTemporalRecovery $c $ref $bad $files).grade -ceq 'Unverified') 'Unsettled reference accepted'
	$enumeration=Clone $m;$enumeration.kind='water-event-coverage-frame-completed';$enumeration.enumerationDomain='NativeCapsuleEffectPlan';$enumeration.completeNativeEnumeration=$true;$enumeration.truncated=$false;$enumeration.eventDomains=@('Contact','Stream');$enumeration.availableEvents=0;$enumeration.capturedEvents=0;$enumeration.eventKeys=@()
	$elision=Get-WaterTemporalEventElision $f $enumeration $event Wake
	Check ($elision.grade -ceq 'ObservedNativeEventElision' -and !$elision.Contains('artifact') -and $elision.current.Count -eq 0) 'Explicit complete native no-draw enumeration rejected or fake byte artifact created'
	$bad=Clone $enumeration;$bad.truncated=$true;Check ((Get-WaterTemporalEventElision $f $bad $event Wake).grade -ceq 'Unverified') 'Truncated enumeration inferred absence'
	$bad=Clone $enumeration;$bad.eventKeys=@($event);$bad.availableEvents=1;$bad.capturedEvents=1;Check ((Get-WaterTemporalEventElision $f $bad $event Wake).grade -ceq 'Unverified') 'Present native event relabelled elided'
	$bad=Clone $enumeration;$bad.colorReadbackSerial=999;Check ((Get-WaterTemporalEventElision $f $bad $event Wake).grade -ceq 'Failed') 'Foreign elision fence accepted'
	$noMaskRef=Clone $ref;$withPhase=Clone $c
	for($i=0;$i -lt 3;$i++){$noMaskRef[$i].Remove('region');$noMaskRef[$i].proof.temporalJitterPhase=2;$withPhase[$i].proof.temporalJitterPhase=2;$withPhase[$i].eventSetPairKey=$noMaskRef[$i].pairKey}
	Check ((Measure-WaterTemporalRecovery $withPhase $noMaskRef $settled $files).grade -ceq 'ObservedEventRecovery') 'Current-only color incorrectly required unavailable normal-history mask'
	$noMaskRef[1].proof.temporalJitterPhase=3;Check ((Measure-WaterTemporalRecovery $withPhase $noMaskRef $settled $files).grade -ceq 'Unverified') 'Wrong current-only raster jitter phase accepted'
	$l=@{eventKind='Wake';sourceId=$source;role='Candidate';grade='Unverified';frames=$c};$other=@{eventKind='Wake';sourceId=$source;role='CurrentOnly';grade='Unverified';frames=$ref}
	$compare=Compare-WaterTemporalLanes $l $other;Check ($compare.exactEventMatches -eq 3 -and $compare.grade -ceq 'Unverified') 'Exact image pairing promoted missing local acceptance'
	$bad=Clone $other;foreach($row in $bad.frames){$row.pairKey='different'};$compare=Compare-WaterTemporalLanes $l $bad;Check ($compare.exactEventMatches -eq 0 -and $compare.cameraPhaseMatches -eq 3 -and $compare.grade -ceq 'Unverified') 'Camera phase overlaps substituted for event match'
	# A later quiet image need not reproduce transient Water time/tessellation.
	# It must prove same authored camera/mode/jitter and three distinct native
	# event-elided, stationary ROI images; candidate/reference equality stays exact.
	$late=Clone $settled;$lateCandidates=Clone $c
	for($i=0;$i -lt 3;$i++){
		$lateCandidates[$i].authoredInputKey='authored';$lateCandidates[$i].settledVisualKey="visual$i"
		$late[$i].authoredInputKey='authored';$late[$i].settledVisualKey="visual$i";$late[$i].cameraPhaseKey="late$i";$late[$i].scope.waterTick='2500';$late[$i].region.grade='ObservedNativeEventElision';$late[$i].admission.waterContacts=$false
	}
	$lateScore=Measure-WaterTemporalRecovery $lateCandidates $ref $late $files
	Check ($lateScore.grade -ceq 'ObservedEventRecovery' -and $lateScore.settledVisualComparability.grade -ceq 'ObservedLocalReturnToRest') 'Actual later stationary ROI incorrectly required transient Water time'
	$bad=Clone $late;$bad[1].authoredInputKey='changed';Check ((Measure-WaterTemporalRecovery $lateCandidates $ref $bad $files).grade -ceq 'Unverified') 'Late changed authored closure accepted'
	$bad=Clone $late;$bad[1].color.frame=$bad[0].color.frame;Check ((Measure-WaterTemporalRecovery $lateCandidates $ref $bad $files).grade -ceq 'Unverified') 'One late image repeated as three rest observations'
	Import-Module (Join-Path $PSScriptRoot 'WaterTemporalBoundaryEvidence.psm1') -Force
	$hf=Frame 401 400 Candidate hdr;$hf.admission.waterTarget=22;$hf.scope.waterEpoch='2';$hf.scope.waterRevision='20';$hf.proof.temporalJitterPhase=2
	$hm=Region $hf @([uint32]0xc0000410L,0,0,0) hdr;$hf.region=Get-WaterTemporalEventRegion $hf $hm Wake $files
	$words=[single[]]@(0.25,0.25,0.25,1,0.25,0.25,0.25,1,0.25,0.25,0.25,1,0.25,0.25,0.25,1);$hdr=[byte[]]::new(64);[Buffer]::BlockCopy($words,0,$hdr,0,64)
	[IO.File]::WriteAllBytes((Join-Path $root 'normal-hdr.bin'),$hdr);[IO.File]::WriteAllBytes((Join-Path $root 'reference-hdr.bin'),$hdr)
	$boundary=@{schemaVersion=1;kind='water-temporal-boundary-pair-completed';proofScope='SameCommandTemporalBoundaryHDR';frame=401;temporalRecording=1001;historyToken=1;normalPreviousFrame=400;publicationIndex=0;waterTarget=22;waterRevision=20;waterEpoch=2;waterTick=10;jitterPhase=2;currentJitterUV=@(0,0);previousJitterUV=@(0,0);sharpening=0;coveringFenceEpoch=99;submissionSerial=99;frameSlot=0;format=109;width=2;height=2;normalPath='normal-hdr.bin';currentOnlyPath='reference-hdr.bin';normalBytes=64;currentOnlyBytes=64}
	function BoundaryTrace($value){[IO.File]::WriteAllText((Join-Path $root 'stderr.log'),('WATER_NATIVE '+(ConvertTo-Json $value -Depth 40 -Compress)+"`n"))}
	$hl=@{root=$root;eventKind='Wake';sourceId=$source;frames=@($hf);eventFrames=@($hf)};BoundaryTrace $boundary
	$hb=Get-WaterTemporalBoundaryEvidence $hl $files
	Check ($hb.frames.Count -eq 1 -and $hb.frames[0].byteIdentical -and $hb.positiveVacatedEvents -eq 1 -and $hb.grade -ceq 'Unverified') ('Identical HDR subset promoted acceptance or failed byte proof '+($hb.rejected|ConvertTo-Json))
	Check ((Measure-WaterTemporalBoundaryRecovery $hb 800 $files).sequences[0].grade -ceq 'Unverified') 'One HDR pair accepted as three recovered views'
	$halfWords=[uint16[]]@($words|ForEach-Object {[BitConverter]::HalfToUInt16Bits([Half]$_)});$halfBytes=[byte[]]::new(32);[Buffer]::BlockCopy($halfWords,0,$halfBytes,0,32);[IO.File]::WriteAllBytes((Join-Path $root 'normal-half.bin'),$halfBytes);[IO.File]::WriteAllBytes((Join-Path $root 'reference-half.bin'),$halfBytes)
	$halfBoundary=Clone $boundary;$halfBoundary.format=97;$halfBoundary.normalBytes=32;$halfBoundary.currentOnlyBytes=32;$halfBoundary.normalPath='normal-half.bin';$halfBoundary.currentOnlyPath='reference-half.bin';BoundaryTrace $halfBoundary
	$halfProof=Get-WaterTemporalBoundaryEvidence $hl $files;Check ($halfProof.frames.Count -eq 1 -and [Math]::Abs($halfProof.frames[0].vacated[0].minimumCurrentOnlyLuminance-.25) -lt 1e-12) 'Actual HDR16 decoding failed'
	BoundaryTrace $boundary
	$goodHDR=Clone $hb;$cohort=@()
	for($i=0;$i -lt 3;$i++){
		$entry=Clone $goodHDR.frames[0];$entry.boundary.frame=401+$i;$entry.boundary.normalPreviousFrame=400+$i;$entry.nativeFrame.color.frame=401+$i;$entry.nativeFrame.proof.temporalPreviousFrameId=400+$i
		$entry.nativeFrame.authoredInputKey='same-authored';$entry.nativeFrame.settledVisualKey="jitter$i"
		foreach($k in @('samples','aaMode','upscalingMode')){$entry.nativeFrame.proof[$k]=1};$entry.nativeFrame.proof.internalExtent=@(2,2);$entry.nativeFrame.proof.outputExtent=@(2,2)
		$cohort+=,$entry
		$q=Clone $entry;$q.boundary.frame=801+$i;$q.boundary.normalPreviousFrame=800+$i;$q.boundary.waterTick=900+$i;$q.nativeFrame.color.frame=801+$i;$q.nativeFrame.scope.waterTick=[string](900+$i);$q.nativeFrame.admission.waterTick=900+$i;$q.nativeFrame.admission.waterContacts=$false;$q.nativeFrame.proof.temporalPreviousFrameId=800+$i;$q.regions=@()
		$enum=Clone $enumeration;foreach($k in @('frame','renderer','backend','publicationIndex','settingsRevision','presentationTarget','frameSlot','coveringFenceEpoch')){$enum[$k]=$q.nativeFrame.color[$k]};$enum.waterTick=900+$i;$enum.temporalPreviousFrameId=800+$i
		$q.nativeFrame.enumeration=@($enum);$cohort+=,$q
	}
	$proof=@{frames=$cohort;eventKind='Wake'};$measured=Measure-WaterTemporalBoundaryRecovery $proof 800 $files
	Check (@($measured.sequences|Where-Object grade -CEQ 'ObservedFixedCameraHDRRecoverySubset').Count -eq 1) ('Complete exact synthetic HDR recovery rejected '+($measured|ConvertTo-Json -Depth 5))
	Check (@((Measure-WaterTemporalBoundaryRecovery $proof 800 $files -SettledReplicatesPerPhase 3).sequences|Where-Object grade -CEQ 'ObservedFixedCameraHDRRecoverySubset').Count -eq 0) 'Missing same-phase independent rest replicas accepted'
	$replicated=Clone $proof
	foreach($q in @($proof.frames|Where-Object {[uint64]$_.boundary.frame -ge 800})){foreach($offset in 8,16){$copy=Clone $q;$copy.boundary.frame=[uint64]$copy.boundary.frame+$offset;$copy.boundary.normalPreviousFrame=[uint64]$copy.boundary.normalPreviousFrame+$offset;$copy.nativeFrame.color.frame=[uint64]$copy.nativeFrame.color.frame+$offset;$copy.nativeFrame.proof.temporalPreviousFrameId=[uint64]$copy.nativeFrame.proof.temporalPreviousFrameId+$offset;foreach($enum in $copy.nativeFrame.enumeration){$enum.frame=$copy.nativeFrame.color.frame;$enum.temporalPreviousFrameId=$copy.nativeFrame.proof.temporalPreviousFrameId};$replicated.frames+=,$copy}}
	$phased=Measure-WaterTemporalBoundaryRecovery $replicated 800 $files -SettledReplicatesPerPhase 3
	Check (@($phased.sequences|Where-Object grade -CEQ 'ObservedFixedCameraHDRRecoverySubset').Count -eq 1) ('Actual three-per-phase rest groups rejected '+($phased|ConvertTo-Json -Depth 5))
	$bad=Clone $replicated;$quietRows=@($bad.frames|Where-Object {[uint64]$_.boundary.frame -ge 800});$quietRows[-1].nativeFrame.settledVisualKey='different-phase';Check (@((Measure-WaterTemporalBoundaryRecovery $bad 800 $files -SettledReplicatesPerPhase 3).sequences|Where-Object grade -CEQ 'ObservedFixedCameraHDRRecoverySubset').Count -eq 0) 'Wrong-phase quiet replica accepted'
	$bad=Clone $proof;$bad.frames[2].nativeFrame.scope.viewLifetime='changed';Check (@((Measure-WaterTemporalBoundaryRecovery $bad 800 $files).sequences|Where-Object grade -CEQ 'ObservedFixedCameraHDRRecoverySubset').Count -eq 0) 'HDR recovery crossed changed view lifetime'
	foreach($field in @('temporalRecording','jitterPhase','normalBytes','waterTarget')){$bad=Clone $boundary;$bad[$field]=999;BoundaryTrace $bad;$hb=Get-WaterTemporalBoundaryEvidence $hl $files;Check ($hb.frames.Count -eq 0 -and $hb.rejected.Count -eq 1) ('Foreign boundary owner accepted '+$field)}
	$bad=Clone $boundary;$bad.normalPath='../normal-hdr.bin';BoundaryTrace $bad;Check ((Get-WaterTemporalBoundaryEvidence $hl $files).frames.Count -eq 0) 'Unsafe native HDR path accepted'
	"PASS $checks CPU/artifact adversarial checks; synthetic receipts are not native acceptance"
} finally {
	# Remove only files created beneath this fresh test-owned directory.
	foreach($file in Get-ChildItem -LiteralPath $root -File){[IO.File]::Delete($file.FullName)};[IO.Directory]::Delete($root)
}
