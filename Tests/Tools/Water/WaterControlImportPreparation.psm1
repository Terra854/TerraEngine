#requires -Version 7.4
# Ordinary fresh-copy cook preparation. Explicit Invoke alone starts an owned
# normal editor; it never changes a pinned scene/script/game/profile input.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function CI-Need($v,$why){if(!$v){throw $why}}
function CI-Init($root){$root=(Resolve-Path $root).Path;$script:CIFiles=Import-Module (Join-Path $root 'WaterProbeFiles.psm1') -PassThru;$script:CIHosts=Import-Module (Join-Path $root 'WaterProbeHosts.psm1') -PassThru;$script:CIPool=Import-Module (Join-Path $root 'WaterPoolReplay.psm1') -PassThru}
function CI-Read($p){& $script:CIFiles {param($p) Read-WaterProbeJson $p} $p}
function CI-Pin($r,$p){& $script:CIFiles {param($r,$p) Get-WaterProbeArtifact $r $p} $r $p}
function CI-Write($p,$v){& $script:CIFiles {param($p,$v) Write-WaterProbeJson $p $v} $p $v}
function Test-WaterControlManagedWorkspace {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan)
	CI-Init $Plan.tools;$path=Join-Path $Plan.project 'Assembly-CSharp.csproj';$pin=CI-Pin $Plan.project 'Assembly-CSharp.csproj'
	CI-Need ($null -ne $pin) 'Managed workspace missing'
	$settings=[Xml.XmlReaderSettings]::new();$settings.DtdProcessing=[Xml.DtdProcessing]::Prohibit;$settings.XmlResolver=$null;$settings.IgnoreComments=$true
	$reader=[Xml.XmlReader]::Create($path,$settings);$doc=[Xml.XmlDocument]::new();try{$doc.Load($reader)}finally{$reader.Dispose()}
	$root=$doc.DocumentElement;CI-Need ($root.Name -ceq 'Project' -and $root.NamespaceURI -ceq '' -and $root.Attributes.Count -eq 1 -and $root.GetAttribute('Sdk') -ceq 'Microsoft.NET.Sdk') 'Unexpected project root/SDK'
	$children=@($root.ChildNodes|Where-Object NodeType -EQ Element);CI-Need ($children.Count -eq 3 -and @($children|Where-Object Name -CEQ 'PropertyGroup').Count -eq 1 -and @($children|Where-Object Name -CEQ 'ItemGroup').Count -eq 2) 'Unexpected project imports/targets/groups'
	$properties=@{TargetFramework='net10.0';ImplicitUsings='enable';Nullable='enable';AllowUnsafeBlocks='true';GenerateAssemblyInfo='false';AppendTargetFrameworkToOutputPath='false';AppendRuntimeIdentifierToOutputPath='false';OutputPath='Build/Assembly-CSharp/';BaseOutputPath='Build/Assembly-CSharp/'}
	$optional=@{EnableDynamicLoading='true';CopyLocalLockFileAssemblies='true'};$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	$pg=$root.SelectSingleNode('PropertyGroup');CI-Need ($pg.Attributes.Count -eq 0) 'Conditional project properties disallowed'
	foreach($prop in $pg.ChildNodes|Where-Object NodeType -EQ Element){CI-Need ($prop.Attributes.Count -eq 0 -and $prop.NamespaceURI -ceq '' -and $prop.SelectNodes('*').Count -eq 0 -and $seen.Add($prop.Name)) 'Duplicate/conditional project property';$expected=if($properties.ContainsKey($prop.Name)){$properties[$prop.Name]}elseif($optional.ContainsKey($prop.Name)){$optional[$prop.Name]}else{$null};CI-Need ($null -ne $expected -and $prop.InnerText -ceq $expected) ('Unexpected project property '+$prop.Name)}
	foreach($key in $properties.Keys){CI-Need ($seen.Contains($key)) ('Missing required project property '+$key)}
	$groups=@($root.SelectNodes('ItemGroup'));$reference=$root.SelectNodes('ItemGroup/Reference');$analyzer=$root.SelectNodes('ItemGroup/Analyzer');$removes=$root.SelectNodes('ItemGroup/Compile')
	CI-Need ($reference.Count -eq 1 -and $analyzer.Count -eq 1) 'Unexpected managed references/analyzers'
	$r=$reference[0];CI-Need ($r.Attributes.Count -eq 1 -and $r.GetAttribute('Include') -ceq 'TerraEngine.CSharp' -and $r.SelectNodes('*').Count -eq 2 -and $r.SelectSingleNode('HintPath').Attributes.Count -eq 0 -and $r.SelectSingleNode('Private').Attributes.Count -eq 0 -and $r.SelectSingleNode('HintPath').SelectNodes('*').Count -eq 0 -and $r.SelectSingleNode('Private').SelectNodes('*').Count -eq 0 -and $r.SelectSingleNode('HintPath').InnerText -ceq '$(MSBuildProjectDirectory)/Build/Assembly-CSharp/References/TerraEngine.CSharp.dll' -and $r.SelectSingleNode('Private').InnerText -ceq 'true') 'Managed facade reference path changed'
	$a=$analyzer[0];CI-Need ($a.Attributes.Count -eq 1 -and $a.GetAttribute('Include') -ceq '$(MSBuildProjectDirectory)/Build/Assembly-CSharp/References/TerraEngine.Export.Generator.dll' -and $a.ChildNodes.Count -eq 0) 'Analyzer path changed'
	$allowed=@('Build\**\*.cs','Library\**\*.cs','Temp\**\*.cs','ProjectSettings\**\*.cs','UserSettings\**\*.cs','Project\Internal\Export\**\*.cs');$removeSet=[Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	foreach($item in $removes){CI-Need ($item.Attributes.Count -eq 1 -and $item.HasAttribute('Remove') -and $item.GetAttribute('Remove') -cin $allowed -and $removeSet.Add($item.GetAttribute('Remove')) -and $item.ChildNodes.Count -eq 0) 'Unexpected compile include/remove'}
	foreach($required in $allowed[0..2]){CI-Need ($removeSet.Contains($required)) 'Generated output is no longer excluded from sources'}
	foreach($g in $groups){CI-Need ($g.Attributes.Count -eq 0) 'Conditional item group disallowed';foreach($item in $g.ChildNodes|Where-Object NodeType -EQ Element){CI-Need ($item.Name -cin @('Reference','Analyzer','Compile') -and $item.NamespaceURI -ceq '') 'Unexpected project item/package/target'}}
	$expectedSources=@($Plan.inputs|Where-Object {$_.path.EndsWith('.cs',[StringComparison]::OrdinalIgnoreCase)});$actualSources=@()
	foreach($file in Get-ChildItem -LiteralPath $Plan.project -File -Recurse -Filter '*.cs'){$relative=[IO.Path]::GetRelativePath($Plan.project,$file.FullName).Replace('\','/');if($relative -match '^(Build|Library|Temp|ProjectSettings|UserSettings|obj)/' -or $relative -match '^Project/Internal/Export/'){continue};$actualSources+=,(CI-Pin $Plan.project $relative)}
	CI-Need ($expectedSources.Count -eq $actualSources.Count) 'Managed source closure count changed'
	foreach($source in $expectedSources){$match=@($actualSources|Where-Object path -CEQ $source.path);CI-Need ($match.Count -eq 1 -and $match[0].sha256 -ceq $source.sha256) 'Authored managed source closure changed'}
	return @{grade='ObservedSafeManagedWorkspaceStructure';kind=$(if($pin.sha256 -ceq $Plan.generatedWorkspace.initial.sha256){'ExactCopiedTemplate'}else{'StockGeneratedWorkspace'});actual=$pin;initialTemplate=$Plan.generatedWorkspace.initial;sourceClosure=$actualSources;scope='Generated workspace only; authored inputs never repinned'}
}
function Get-WaterControlCookedInputs {
	[CmdletBinding()]param([Parameter(Mandatory)][string]$Project,[Parameter(Mandatory)][string]$WaterToolRoot)
	CI-Init $WaterToolRoot;$rows=@();$issues=@()
	$assets=@(Get-ChildItem (Join-Path $Project 'Assets') -File|Where-Object Extension -in '.obj','.tmat','.tewaterdepth')
	if($assets.Count -eq 0){$issues+='No ordinary root source assets'}
	foreach($a in $assets){
		try{
			$m=CI-Read ($a.FullName+'.meta');CI-Need ($m.compiledPath -is [string] -and $m.guid -is [string] -and $m.guid -cmatch '^[0-9a-f]{32}$' -and $m.guid -cne ('0'*32)) 'Typed source metadata missing'
			$pin=CI-Pin (Join-Path $Project 'Build/Assets') $m.compiledPath;CI-Need ($null -ne $pin -and [long]$pin.bytes -gt 0) 'Actual compiled asset absent/empty'
			$rows+=,@{source=('Assets/'+$a.Name);sourceSha256=(Get-FileHash $a.FullName -Algorithm SHA256).Hash.ToLowerInvariant();assetId=$m.guid;importer=$m.importerName;compiled=$pin;metadataSha256=(Get-FileHash ($a.FullName+'.meta') -Algorithm SHA256).Hash.ToLowerInvariant()}
		}catch{$issues+=,$a.Name+': '+$_.Exception.Message}
	}
	return @{grade=$(if($issues.Count){'Unverified'}else{'ObservedActualCookedAssetFiles'});assets=$rows;issues=$issues;scope='Actual metadata/cooked bytes only; no queued import apply, native resource residency or gameplay proof'}
}
function Invoke-WaterControlImportPreparation {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[ValidateRange(1024,65535)][int]$Port=43528)
	CI-Init $Plan.tools;CI-Need ($IsWindows -and $env:TERRAENGINE_WATER_NATIVE_ACCEPTANCE -ceq '1') 'Explicit native opt-in required'
	CI-Need (@(Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue).Count -eq 0) 'Import preparation needs a free owned port'
	$root=Join-Path $Plan.root 'ExportPreparation';CI-Need (!(Test-Path $root)) 'Fresh preparation directory required';$null=[IO.Directory]::CreateDirectory($root)
	$workspaceBefore=Test-WaterControlManagedWorkspace $Plan
	$initialProof=Join-Path $Plan.root 'managed-initial-template-compile.json';CI-Need (Test-Path $initialProof) 'Compile exact initial template before editor preparation';$compile=CI-Read $initialProof;CI-Need ($compile.templateSha256 -ceq $Plan.generatedWorkspace.initial.sha256 -and $compile.exitCode -eq 0) 'Initial template compile provenance mismatch'
	$before=@();foreach($pin in $Plan.inputs){$actual=CI-Pin $Plan.project $pin.path;CI-Need ($null -ne $actual -and $actual.sha256 -ceq $pin.sha256) 'Pinned authored/reference input changed before prep';$before+=,$actual}
	$raw=@(Get-ChildItem (Join-Path $Plan.project 'Assets') -File|Where-Object Extension -in '.obj','.tmat','.tewaterdepth'|ForEach-Object {@{path=('Assets/'+$_.Name);sha256=(Get-FileHash $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()}})
	$prefs=Join-Path $root 'preferences.json';CI-Write $prefs @{recentProjects=@();autoBuildScripts=$true;editorMcpEnabled=$true;editorMcpWriteModeDefault='writes_enabled';editorMcpListenPort=$Port;rendererDiagnosticsPreferencesInitialized=$true;vulkanValidationLayers=$true;renderDebugDiagnostics=$true}
	$environment=& $script:CIPool {param($p,$r) Get-WaterPoolEnvironment $p $r} $Plan $root;$environment.TERRAENGINE_EDITOR_PREFS_SESSION_PATH=$prefs
	foreach($k in @('TERRAENGINE_WATER_SAMPLE_ROOT','TERRAENGINE_WATER_POUR_CONTROL_ROOT','TERRAENGINE_WATER_PREVIEW_PLAN','TERRAENGINE_WATER_PREVIEW_RUN_NONCE','TERRAENGINE_WATER_PREVIEW_BODY_ID')){$environment[$k]=''}
	$owner=& $script:CIHosts {param($p,$r,$e) Start-WaterHost (Join-Path $p.install 'Editor/TerraEngine-Editor.exe') @('--project',$p.project) $r $e} $Plan $root $environment
	$result=@{grade='Unverified';imports=@();cooked=$null;process=$null;failure=$null;authoredInputsUnchanged=$false;rawSourcesUnchanged=$false}
	$log=Join-Path $root 'rpc.jsonl'
	try{
		$null=& $script:CIPool {param($o,$port,$p,$log) Wait-WaterPoolCondition $o.process 'owned import project' {$l=@(Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue);if($l.Count -ne 1 -or $l[0].OwningProcess -ne $o.process.Id){return};$v=(Invoke-WaterPoolTool $port 'project.state' @{} $log).data;if($v.projectRoot -ieq $p.project -and !$v.assetImportsActive){$v}} 120} $owner $Port $Plan $log
		foreach($a in $raw){$receipt=& $script:CIPool {param($port,$path,$log) Invoke-WaterPoolTool $port 'asset.import' @{path=$path;force=$false} $log} $Port $a.path $log;$result.imports+=,@{path=$a.path;receipt=$receipt.data}}
		$clock=[Diagnostics.Stopwatch]::StartNew()
		do{
			CI-Need (!$owner.process.HasExited) 'Import preparation host exited early'
			$v=& $script:CIPool {param($port,$log) (Invoke-WaterPoolTool $port 'project.state' @{} $log).data} $Port $log
			# Read completed files only after the actual importer reports idle,
			# avoiding a diagnostic hash reader racing an active atomic replacement.
			if(!$v.assetImportsActive){$result.cooked=Get-WaterControlCookedInputs -Project $Plan.project -WaterToolRoot $Plan.tools;if($result.cooked.grade -ceq 'ObservedActualCookedAssetFiles'){break}};Start-Sleep -Milliseconds 200
		}while($clock.Elapsed.TotalSeconds -lt 120)
		CI-Need ($null -ne $result.cooked -and $result.cooked.grade -ceq 'ObservedActualCookedAssetFiles' -and !$v.assetImportsActive) 'Ordinary imports did not produce all real compiled outputs'
	} catch{$result.failure=$_.Exception.Message} finally{$result.process=& $script:CIHosts {param($o) Close-WaterHost $o} $owner}
	try{
		$changed = @($before | Where-Object {
			$after = CI-Pin $Plan.project $_.path
			$null -eq $after -or $after.sha256 -cne $_.sha256
		})
		$result.authoredInputsUnchanged = $changed.Count -eq 0
		$result.authoredInputsPreserved = $result.authoredInputsUnchanged
		if ($changed.Count -gt 0) {
			# The original Pool template ships placeholder importer timestamps and
			# compact editor settings. Validate their exact before/after contract.
			$generatedInputsModule = Import-Module (Join-Path $Plan.tools 'WaterControlGeneratedInputs.psm1') -PassThru
			$result.generatedPreparationInputs = & $generatedInputsModule {
				param($plan)
				Test-WaterControlGeneratedInputs -Plan $plan `
					-OriginalProjectRoot (Join-Path $plan.fixture 'project') -WaterToolRoot $plan.tools
			} $Plan
			$result.authoredInputsPreserved = $result.generatedPreparationInputs.authoredInputsPreserved
		}
		CI-Need $result.authoredInputsPreserved ('Pinned authored/reference changes were not qualified: ' + (($changed | ForEach-Object { $_.path }) -join ', '))
		foreach($pin in $raw){$after=CI-Pin $Plan.project $pin.path;CI-Need ($null -ne $after -and $after.sha256 -ceq $pin.sha256) 'Original asset bytes changed during preparation'};$result.rawSourcesUnchanged=$true
		$result.generatedWorkspace=@{before=$workspaceBefore;after=(Test-WaterControlManagedWorkspace $Plan)}
		CI-Need (!$result.process.forced -and $result.process.exitCode -eq 0) 'Owned preparation editor did not close normally'
		CI-Need ($null -eq $result.failure) 'Actual preparation failed'
		$result.grade='ObservedOwnedEditorImportPreparation'
	}catch{if(!$result.failure){$result.failure=$_.Exception.Message}}
	CI-Write (Join-Path $root 'preparation.json') $result;return $result
}
Export-ModuleMember -Function Get-WaterControlCookedInputs,Invoke-WaterControlImportPreparation,Test-WaterControlManagedWorkspace
