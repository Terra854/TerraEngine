#requires -Version 7.4
<# Independently authored moving-edges inputs; original frozen bytes stay unchanged.
Author only (no editor/GPU): -AuthorOnly -OutputDirectory <fresh>.
Materialize through installed normal importer: -InstallRoot <Testing/Build>
-OutputDirectory <fresh> [-McpPort 43219]. Coordinate GPU ownership first.
Continuous supplies the original three moving meshes and background, as used by
cut and resize replays. The other recipes also import the frozen initial occluder.
This helper produces assets only, never rendered-quality acceptance.
#>
[CmdletBinding()]
param([Parameter(Mandatory)][string]$OutputDirectory,[string]$InstallRoot,
 [string]$FixturePath=(Join-Path $PSScriptRoot '../../Fixtures/PostProcessing/MovingEdgesPoses.json'),
 [int]$McpPort=43219,[switch]$AuthorOnly,
 [ValidateSet('continuous','disocclusion','invalid-motion-wide')][string]$SequenceInput='disocclusion')
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function Disocclusion-Require([bool]$Condition,[string]$Message) { if(!$Condition){throw $Message} }
function Disocclusion-WriteJson([string]$Path,$Value) {
	$text=ConvertTo-Json -InputObject $Value -Depth 80
	[IO.File]::WriteAllText($Path+'.pending',$text,[Text.UTF8Encoding]::new($false))
	[IO.File]::Move($Path+'.pending',$Path,$true)
}
function Disocclusion-Read([string]$Path) {
	$stream=[IO.File]::Open($Path,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
	$reader=[IO.StreamReader]::new($stream)
	try{return $reader.ReadToEnd()|ConvertFrom-Json -AsHashtable}finally{$reader.Dispose()}
}
function Disocclusion-Start([string]$Executable,[string[]]$Arguments,[string]$Root,[hashtable]$Environment) {
	$start=[Diagnostics.ProcessStartInfo]::new($Executable);$start.UseShellExecute=$false;$start.CreateNoWindow=$true
	$start.WindowStyle=[Diagnostics.ProcessWindowStyle]::Hidden;$start.WorkingDirectory=Split-Path $Executable
	$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
	foreach($a in $Arguments){$start.ArgumentList.Add($a)};foreach($key in $Environment.Keys){$start.Environment[$key]=[string]$Environment[$key]}
	$p=[Diagnostics.Process]::Start($start)
	# Scope live diagnostics to this owned process while its stream copy runs.
	$out=[IO.File]::Open((Join-Path $Root 'stdout.log'),[IO.FileMode]::Create,[IO.FileAccess]::Write,[IO.FileShare]::Read)
	$err=[IO.File]::Open((Join-Path $Root 'stderr.log'),[IO.FileMode]::Create,[IO.FileAccess]::Write,[IO.FileShare]::Read)
	return @{process=$p;out=$out;err=$err;outTask=$p.StandardOutput.BaseStream.CopyToAsync($out);errTask=$p.StandardError.BaseStream.CopyToAsync($err)}
}
function Disocclusion-Stop($Owner) {
	$forced=$false
	try {if(!$Owner.process.HasExited){$null=$Owner.process.CloseMainWindow();if(!$Owner.process.WaitForExit(10000)){$forced=$true;$Owner.process.Kill($true);$Owner.process.WaitForExit()}}
		$null=$Owner.outTask.GetAwaiter().GetResult();$null=$Owner.errTask.GetAwaiter().GetResult()
		return @{forcedTermination=$forced;exitCode=$Owner.process.ExitCode}
	}finally{$Owner.out.Dispose();$Owner.err.Dispose();$Owner.process.Dispose()}
}
function Disocclusion-Tool([int]$Port,[string]$Name,[hashtable]$Arguments=@{},[int]$Timeout=10) {
	$body=@{jsonrpc='2.0';id=[guid]::NewGuid().ToString('N');method='tools/call';params=@{name=$Name;arguments=$Arguments}}|ConvertTo-Json -Depth 50 -Compress
	$r=Invoke-RestMethod -Uri "http://127.0.0.1:$Port/mcp" -Method Post -ContentType 'application/json' -Body $body -TimeoutSec $Timeout
	Disocclusion-Require ($null  -eq  $r.PSObject.Properties['error']) 'Owned matrix editor returned a JSON-RPC error.'
	$text=@($r.result.content|Where-Object type   -CEQ   'text');Disocclusion-Require ($text.Count  -eq  1) 'Native tool envelope is ambiguous.'
	$reply=$text[0].text|ConvertFrom-Json -AsHashtable;Disocclusion-Require $reply.ok "Native tool failed: $Name"
	return $reply.data
}
function Disocclusion-InitialCamera($Camera) {
	# The ordinary camera object owns the frozen origin. The Testing renderer
	# selects its shared orthographic projection for this exact protocol.
	$Camera.name='MatrixCamera';$Camera.uuid='73000000000000000000000000000001'
	$Camera.components.Transform.WorldPose.position.offsetMetres=@(0,0,0)
	$Camera.components.Transform.ParentRelativePose.translationMetres=@(0,0,0)
	return $Camera
}
function Disocclusion-NewGltf([string]$FrozenPath,[string]$Destination) {
	# Authored glTF/binary inputs only. Actual import/cook and deformation proof
	# remain native operations. Nothing here generates pixels or GPU evidence.
	$fixture=Disocclusion-Read $FrozenPath
	Disocclusion-Require ((Get-FileHash $FrozenPath -Algorithm SHA256).Hash  -ieq  '2ab4d4557f4f9a38069d21dfc314388248c153580bbd7d5662e32190caf60787') 'Frozen materializer input differs.'
	if($SequenceInput -ceq 'invalid-motion-wide'){
		# A separate explicitly derived asset recipe; source frozen bytes remain intact.
		foreach($record in $fixture.poses){foreach($g in $record.pose.geometry){if($g.id -ceq 'deforming-ribbon'){for($v=0;$v -lt 4;++$v){$g.verticesTicks[$v][1]+=$(if($v -in @(0,3)){-32768}else{32768})}}}}
	}
	$blob=[IO.MemoryStream]::new();$writer=[IO.BinaryWriter]::new($blob)
	$views=[Collections.Generic.List[object]]::new();$accessors=[Collections.Generic.List[object]]::new()
	$materials=[Collections.Generic.List[object]]::new();$meshes=[Collections.Generic.List[object]]::new();$nodes=[Collections.Generic.List[object]]::new()
	function Add-Accessor($Values,[int]$Components,[string]$Type,[string]$Format,[int]$ComponentType,[bool]$Bounds=$false) {
		while($blob.Position%4){$writer.Write([byte]0)};$offset=$blob.Position
		foreach($value in $Values){foreach($number in $value){if($Format  -ceq  'H'){$writer.Write([uint16]$number)}else{$writer.Write([single]$number)}}}
		$view=$views.Count;$views.Add(@{buffer=0;byteOffset=$offset;byteLength=$blob.Position-$offset})
		$accessor=@{bufferView=$view;componentType=$ComponentType;count=@($Values).Count;type=$Type}
		if($Bounds){$lo=@();$hi=@();for($axis=0;$axis  -lt  $Components;++$axis){$column=@($Values|ForEach-Object {$_[$axis]});$lo+=($column|Measure-Object -Minimum).Minimum;$hi+=($column|Measure-Object -Maximum).Maximum};$accessor.min=$lo;$accessor.max=$hi}
		$index=$accessors.Count;$accessors.Add($accessor);return $index
	}
	function World-Vertex($Vertex,[int]$Depth) {return ,@([single]($Vertex[0]/4096.0-320),[single](180-$Vertex[1]/4096.0),[single](-1-$Depth))}
	$geometry=@($fixture.poses[0].pose.geometry)
	if($SequenceInput -cne 'continuous'){
		$sequence=if($SequenceInput -ceq 'invalid-motion-wide'){'invalid-motion'}else{'disocclusion'}
		$geometry+=@($fixture.separateSequences[$sequence].frames[0].pose.geometry|Where-Object id -CEQ occluder)
	}
	$geometry+=@{id='frozen-background';depth=7;radiance=@(.04,.04,.04);world=@(@(-1024,-1024,-8),@(1024,-1024,-8),@(1024,1024,-8),@(-1024,1024,-8))}
	$ribbon=$null
	foreach($g in $geometry){
		$positions=if($g.ContainsKey('world')){$g.world}else{@($g.verticesTicks|ForEach-Object {World-Vertex $_ $g.depth})}
		$attrs=@{POSITION=(Add-Accessor $positions 3 'VEC3' 'f' 5126 $true)
			NORMAL=(Add-Accessor @(@(0,0,1),@(0,0,1),@(0,0,1),@(0,0,1)) 3 'VEC3' 'f' 5126)
			TEXCOORD_0=(Add-Accessor @(@(0,0),@(0,1),@(1,1),@(1,0)) 2 'VEC2' 'f' 5126)}
		if($g.id  -ceq  'deforming-ribbon'){
			$ribbon=$positions
			$attrs.JOINTS_0=Add-Accessor @(@(0,0,0,0),@(0,0,0,0),@(1,0,0,0),@(1,0,0,0)) 4 'VEC4' 'H' 5123
			$attrs.WEIGHTS_0=Add-Accessor @(@(1,0,0,0),@(1,0,0,0),@(1,0,0,0),@(1,0,0,0)) 4 'VEC4' 'f' 5126
		}
		$indices=Add-Accessor @(@(0),@(1),@(2),@(0),@(2),@(3)) 1 'SCALAR' 'H' 5123
		$materials.Add(@{name=$g.id+'-emissive';doubleSided=$true;pbrMetallicRoughness=@{baseColorFactor=@(0,0,0,1);metallicFactor=0;roughnessFactor=1};emissiveFactor=$g.radiance})
		$meshes.Add(@{name=$g.id;primitives=@(@{attributes=$attrs;indices=$indices;material=$materials.Count-1;mode=4})});$nodes.Add(@{name=$g.id;mesh=$meshes.Count-1})
	}
	$root=@();$tip=@();for($axis=0;$axis  -lt  3;++$axis){$root+=[single](($ribbon[0][$axis]+$ribbon[1][$axis])*.5);$tip+=[single](($ribbon[2][$axis]+$ribbon[3][$axis])*.5)}
	$tipLocal=@();for($axis=0;$axis  -lt  3;++$axis){$tipLocal+=[single]($tip[$axis]-$root[$axis])}
	# The joints follow the mesh nodes in every recipe, including the one
	# without an occluder. Only the joint root belongs to the scene roots.
	$rootNode=$nodes.Count;$tipNode=$rootNode+1
	$nodes.Add(@{name='RibbonRoot';translation=$root;children=@($tipNode)});$nodes.Add(@{name='RibbonTip';translation=$tipLocal});$nodes[2].skin=0
	$matrices=@(@(1,0,0,0,0,1,0,0,0,0,1,0,-$root[0],-$root[1],-$root[2],1),@(1,0,0,0,0,1,0,0,0,0,1,0,-$tip[0],-$tip[1],-$tip[2],1))
	$inverse=Add-Accessor $matrices 16 'MAT4' 'f' 5126
	$times=[Collections.Generic.List[object]]::new();$translations=[Collections.Generic.List[object]]::new()
	foreach($record in $fixture.poses){
		$times.Add(@([single]($record.phase/60.0)));$current=@($record.pose.geometry|Where-Object id  -CEQ  'deforming-ribbon')[0]
		$currentPositions=@($current.verticesTicks|ForEach-Object {World-Vertex $_ 1});$local=@()
		for($axis=0;$axis  -lt  3;++$axis){
			$delta=[single]($currentPositions[2][$axis]-$ribbon[2][$axis]);$local+=[single]($tipLocal[$axis]+$delta)
			Disocclusion-Require ([Math]::Abs(([single]($ribbon[3][$axis]+$delta))-$currentPositions[3][$axis])  -le  .00001) 'Frozen ribbon cannot be represented by its real two-joint translation.'
			Disocclusion-Require ($currentPositions[0][$axis]  -eq  $ribbon[0][$axis]  -and  $currentPositions[1][$axis]  -eq  $ribbon[1][$axis]) 'Frozen root vertices changed.'
		};$translations.Add($local)
	}
	$input=Add-Accessor $times.ToArray() 1 'SCALAR' 'f' 5126 $true;$output=Add-Accessor $translations.ToArray() 3 'VEC3' 'f' 5126
	$writer.Flush();$binary=$blob.ToArray();$writer.Dispose();$blob.Dispose()
	$gltf=@{asset=@{version='2.0';generator="TerraEngine game-view $SequenceInput fixture v1"};scene=0
		buffers=@(@{byteLength=$binary.Length;uri=('data:application/octet-stream;base64,'+[Convert]::ToBase64String($binary))})
		bufferViews=$views.ToArray();accessors=$accessors.ToArray();materials=$materials.ToArray();meshes=$meshes.ToArray();nodes=$nodes.ToArray()
		skins=@(@{name='TwoJointRibbon';joints=@($rootNode,$tipNode);skeleton=$rootNode;inverseBindMatrices=$inverse})
		animations=@(@{name='FrozenRibbonContinuous';samplers=@(@{input=$input;output=$output;interpolation='LINEAR'});channels=@(@{sampler=0;target=@{node=$tipNode;path='translation'}})})
		scenes=@(@{name='MovingEdgesContinuous';nodes=@(0..$rootNode)})}
	Disocclusion-WriteJson $Destination $gltf
	return @{path=$Destination;sha256=(Get-FileHash $Destination -Algorithm SHA256).Hash.ToLowerInvariant();joints=2;meshes=$meshes.Count;animationKeys=$times.Count;gpuExecuted=$false;derivedRecipe=$SequenceInput}
}

function Disocclusion-NewOriginalProject([string]$Install,[string]$Root,[int]$Port,[string]$Nonce) {
	# Normal installed import and prefab publication own the asset identities.
	# This prerequisite launches only an owned disposable editor when the runner
	# is explicitly invoked; module import/materialization alone never launches it.
	$work=Join-Path $Root 'original-input';$project=Join-Path $work 'Project';$template=Join-Path $Install 'Tests/Tools/Correctness/Fixtures/ManagedExportProject'
	foreach($dir in @('Assets/Models','Assets/Scenes','ProjectSettings')){$null=[IO.Directory]::CreateDirectory((Join-Path $project $dir))}
	$canonical=Disocclusion-Read (Join-Path $template 'Assets/Scenes/Startup.tescene');$canonical.name='Moving Edges Matrix';$canonical.objects=@(Disocclusion-InitialCamera $canonical.objects[0])
	Disocclusion-WriteJson (Join-Path $project 'Assets/Scenes/MovingEdges.tescene') $canonical
	Disocclusion-WriteJson (Join-Path $project 'game.json') @{name='MatrixInputs';gameId=$Nonce;version='1.0.0';startupScene='Scenes/MovingEdges.tescene'}
	Copy-Item -LiteralPath (Join-Path $template 'ProjectSettings/ProjectSettings.terra') -Destination (Join-Path $project 'ProjectSettings')
	Copy-Item -LiteralPath (Join-Path $template 'ProjectSettings/RenderSettings.json') -Destination (Join-Path $project 'ProjectSettings')
	$renderPath=Join-Path $project 'ProjectSettings/RenderSettings.json';$render=Disocclusion-Read $renderPath
	$render.settings.enableIBL=0;$render.settings.indirectStrength=0.0;$render.settings.variableRateShading=$false
	$render.validationEnabled=$true;Disocclusion-WriteJson $renderPath $render

	$gltf=Join-Path $project 'Assets/Models/MovingEdgesContinuous.gltf'
	$input=Disocclusion-NewGltf (Join-Path $Install 'Tests/Fixtures/PostProcessing/MovingEdgesPoses.json') $gltf
	$prefs=Join-Path $work 'preferences.json';Disocclusion-WriteJson $prefs @{recentProjects=@();autoBuildScripts=$false;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true}
	Disocclusion-Require (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count  -eq  0) 'Materializer port already has an owner.'
	$identities=@{};foreach($binary in @('Editor/TerraEngine-Editor.exe','Editor/TerraEngine.dll')){$identities[$binary]=(Get-FileHash (Join-Path $Install $binary) -Algorithm SHA256).Hash.ToLowerInvariant()}
	$owner=Disocclusion-Start (Join-Path $Install 'Editor/TerraEngine-Editor.exe') @('--project',$project) $work @{TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs;TERRAENGINE_SUPPRESS_PROJECT_RECENTS='1'}
	$proof=@{status='Pending';authored=$input;project=$project;installIdentities=$identities}
	try{
		$clock=[Diagnostics.Stopwatch]::StartNew();$ready=$false
		while($clock.Elapsed.TotalSeconds  -lt  120){
			try{$listener=@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue)
				if($listener.Count  -eq  1  -and  $listener[0].OwningProcess  -eq  $owner.process.Id){$state=Disocclusion-Tool $Port 'project.state';if($state.hasProject  -and  [IO.Path]::GetFullPath($state.projectRoot)  -ieq  $project  -and  !$state.assetImportsActive){$ready=$true;break}}}catch{}
			Disocclusion-Require (!$owner.process.HasExited) 'Materializer editor exited before readiness.';Start-Sleep -Milliseconds 200
		};Disocclusion-Require $ready 'Materializer editor never became ready.'
		$null=Disocclusion-Tool $Port 'asset.import' @{path='Models/MovingEdgesContinuous.gltf';force=$true} 180;$clock.Restart();$receipt=$null
		while($clock.Elapsed.TotalSeconds  -lt  180){if(Test-Path ($gltf+'.import.json')){try{$receipt=Disocclusion-Read ($gltf+'.import.json')}catch{};if($receipt  -and  $receipt.status  -ceq  'Succeeded'){break}};Start-Sleep -Milliseconds 150}
		Disocclusion-Require ($receipt  -and  $receipt.status  -ceq  'Succeeded'  -and  @($receipt.generatedPrefabs).Count  -eq  1  -and  @($receipt.generatedMeshes).Count  -eq  $input.meshes) 'Actual imported frozen assets are incomplete.'
		$instance=Disocclusion-Tool $Port 'prefab.instantiate_many' @{prefab=$receipt.generatedPrefabs[0].guid;count=1;columns=1;spacing=1;origin=@(0,0,0);namePrefix='MovingEdges'}
		Disocclusion-Require ($instance.instanceCount  -eq  1  -and  $instance.rootCount  -eq  1) 'Actual frozen prefab instance is incomplete.'
		$null=Disocclusion-Tool $Port 'scene.save';$proof.import=$receipt;$proof.instantiation=$instance;$proof.status='Imported'
	}finally{$proof.lifecycle=Disocclusion-Stop $owner;Disocclusion-WriteJson (Join-Path $work 'materialization.json') $proof}
	Disocclusion-Require (!$proof.lifecycle.forcedTermination  -and  $proof.lifecycle.exitCode  -eq  0) 'Materializer editor did not exit cleanly.'
	return $project
}

Disocclusion-Require (!(Test-Path -LiteralPath $OutputDirectory)) 'Output directory must be fresh.'
$root=[IO.Path]::GetFullPath($OutputDirectory);$null=[IO.Directory]::CreateDirectory($root)
if($AuthorOnly) {
 $result=Disocclusion-NewGltf $FixturePath (Join-Path $root 'MovingEdgesDisocclusion.gltf')
 Disocclusion-WriteJson (Join-Path $root 'authoring.json') $result
 $result|ConvertTo-Json -Depth 8
} else {
 Disocclusion-Require (![string]::IsNullOrWhiteSpace($InstallRoot)) 'Installed importer root required.'
 Disocclusion-NewOriginalProject ([IO.Path]::GetFullPath($InstallRoot)) $root $McpPort ([guid]::NewGuid().ToString('N'))
}
