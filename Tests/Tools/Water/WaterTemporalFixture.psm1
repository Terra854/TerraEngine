#requires -Version 7.4
# Changes only a derived, freshly copied validation scene. Original authored
# fixture source files remain immutable and every exact before/after is retained.
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
function Set-WaterTemporalHighContrastFixture {
	[CmdletBinding()]param([Parameter(Mandatory)]$Plan,[Parameter(Mandatory)][ValidateSet('Wake','Splash','Pour')][string]$EventKind,[Parameter(Mandatory)][string]$RecipePath)
	$files=Import-Module (Join-Path $Plan.tools 'WaterProbeFiles.psm1') -PassThru
	$recipe=& $files {param($p) Read-WaterProbeJson $p} $RecipePath
	if($recipe.schemaVersion -ne 1 -or $recipe.fixtureId -cne 'water-temporal-local-contrast-v1'){throw 'Unknown local contrast recipe'}
	$case=@($recipe.cases|Where-Object eventKind -CEQ $EventKind);if($case.Count -ne 1){throw 'One actual supported event recipe required'};$case=$case[0]
	if($EventKind -ceq 'Splash' -and $Plan.originalDynamicScene.path -cnotin $case.originalScenes){throw 'Unsupported original Dynamic scene for local camera recipe'}
	$pin=@($Plan.inputs|Where-Object path -CEQ $Plan.scene);$path=Join-Path $Plan.project $Plan.scene
	$before=& $files {param($r,$p) Get-WaterProbeArtifact $r $p} $Plan.project $Plan.scene
	if($pin.Count -ne 1 -or !$before -or $pin[0].sha256 -cne $before.sha256){throw 'Derived scene initial pin differs'}
	$scene=& $files {param($p) Read-WaterProbeJson $p} $path
	$camera=@($scene.objects|Where-Object {$_.components.Contains('CameraComponent')});$body=@($scene.objects|Where-Object uuid -CEQ $case.bodyId);$source=@($scene.objects|Where-Object uuid -CEQ $case.sourceId)
	if($camera.Count -ne 1 -or $body.Count -ne 1 -or $source.Count -ne 1){throw 'Exact existing camera/body/source missing'}
	$raw=[IO.File]::ReadAllBytes($path);$backup=Join-Path $Plan.root 'local-contrast-original-scene.json';if(Test-Path $backup){throw 'Local contrast derivation already attempted'}
	[IO.File]::WriteAllBytes($backup,$raw)
	$angle=[Math]::Atan2([double]$case.cameraPositionMetres[1]-$case.lookAtMetres[1],[double]$case.cameraPositionMetres[2]-$case.lookAtMetres[2]);$rotation=@([Math]::Cos($angle/2),-[Math]::Sin($angle/2),0.0,0.0)
	if($case.cameraPositionMetres[0] -ne $case.lookAtMetres[0]){throw 'Local fixed-camera recipe requires no yaw'}
	$transform=$camera[0].components.Transform
	if(@($transform.WorldPose.position.cell.Values|Where-Object {[string]$_ -cne '0'}).Count){throw 'Local recipe does not flatten nonzero canonical cells'}
	$transform.WorldPose.position.offsetMetres=$case.cameraPositionMetres;$transform.WorldPose.rotation=$rotation
	$transform.ParentRelativePose.translationMetres=$case.cameraPositionMetres;$transform.ParentRelativePose.rotation=$rotation
	$camera[0].components.CameraComponent.verticalFovDegrees=$recipe.camera.verticalFovDegrees;$camera[0].components.CameraComponent.nearPlane=$recipe.camera.nearPlane
	$water=$body[0].components.WaterBodyComponent;if(!$water.Contains('appearance')){$water.appearance=@{}}
	foreach($key in $recipe.appearance.Keys){$water.appearance[$key]=$recipe.appearance[$key]}
	& $files {param($p,$v) Write-WaterProbeJson $p $v} $path $scene
	$after=& $files {param($r,$p) Get-WaterProbeArtifact $r $p} $Plan.project $Plan.scene
	$Plan.inputs=@($Plan.inputs|ForEach-Object {if($_.path -ceq $Plan.scene){$after}else{$_}})
	$Plan.localContrast=@{fixtureId=$recipe.fixtureId;grade='AuthoredInputOnly';eventKind=$EventKind;recipe=(& $files {param($r,$p) Get-WaterProbeArtifact $r $p} (Split-Path $RecipePath -Parent) (Split-Path $RecipePath -Leaf));before=$before;after=$after;beforeBytesPath=$backup;cameraPositionMetres=$case.cameraPositionMetres;lookAtMetres=$case.lookAtMetres;appearance=$recipe.appearance;changedFields=@('Camera.Transform.WorldPose','Camera.Transform.ParentRelativePose','Camera.verticalFovDegrees','Camera.nearPlane','Water.appearance');scope='No source dynamics, contact radius/intensity, event selection, graphics settings or Water boundaries changed'}
	& $files {param($p,$v) Write-WaterProbeJson $p $v} (Join-Path $Plan.root 'kinematic-plan.json') $Plan
	return $Plan
}
# Only this derived profile adds a sidecar outside the shared Pool allowlist.
# Preserve the failed common-preparation record and independently qualify its
# exact normalization; never repin source/scene/physics/profile payload bytes.
function Resolve-WaterTemporalImportNormalization($Plan,$Preparation){
	$files=Import-Module (Join-Path $Plan.tools 'WaterProbeFiles.psm1') -PassThru
	if($Preparation.grade -ceq 'ObservedOwnedEditorImportPreparation'){return @{grade='SharedPreparationAccepted';originalGrade=$Preparation.grade}}
	$relative='Assets/WaterDynamicTemporal.tepostprofile.meta'
	if($Preparation.grade -cne 'Unverified' -or $Preparation.failure -isnot [string] -or !$Preparation.failure.StartsWith('Pinned authored/reference changes were not qualified:',[StringComparison]::Ordinal)){throw 'Preparation failed outside exact generated input normalization'}
	if(!$Plan.Contains('dynamicProfileMetadataInitial') -or !$Preparation.process -or $Preparation.process.forced -or $Preparation.process.exitCode -ne 0 -or !$Preparation.cooked -or $Preparation.cooked.grade -cne 'ObservedActualCookedAssetFiles'){throw 'No clean completed original import to qualify'}
	$initial=$Plan.dynamicProfileMetadataInitial;$bytes=[Convert]::FromBase64String($initial.bytesBase64)
	$hash=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($bytes)).ToLowerInvariant()
	$pin=@($Plan.inputs|Where-Object path -CEQ $relative)
	if($pin.Count -ne 1 -or $hash -cne $pin[0].sha256 -or $bytes.Length -ne [long]$pin[0].bytes){throw 'Initial derived metadata byte pin mismatch'}
	$a=[Text.Encoding]::UTF8.GetString($bytes)|ConvertFrom-Json -AsHashtable;$b=Read-WaterProbeJson (Join-Path $Plan.project $relative)
	$keys=@('compiledPath','guid','importerName','lastModified','settings','sourcePath')|Sort-Object
	if((@($a.Keys|Sort-Object)-join ',') -cne ($keys-join ',') -or (@($b.Keys|Sort-Object)-join ',') -cne ($keys-join ',')){throw 'Derived metadata schema changed'}
	$files=Import-Module (Join-Path $Plan.tools 'WaterProbeFiles.psm1') -PassThru
	$canonical={param($v) & $files {param($value) ConvertTo-WaterProbeCanonicalValue $value|ConvertTo-Json -Depth 90 -Compress} $v}
	foreach($key in @('compiledPath','guid','importerName','settings','sourcePath')){if((& $canonical $a[$key]) -cne (& $canonical $b[$key])){throw ('Derived profile authored metadata changed '+$key)}}
	if($a.guid -cne 'e5900000000000000000000000000001' -or $a.importerName -cne 'PostProcessProfileImporter' -or $a.compiledPath -cne 'WaterDynamicTemporal.tepostprofile' -or $a.sourcePath -cne $a.compiledPath -or $a.settings.Count -ne 0 -or $a.lastModified -ne 0 -or ($b.lastModified -isnot [long] -and $b.lastModified -isnot [int])){throw 'Derived exact profile identity/import contract changed'}
	$source='Assets/WaterDynamicTemporal.tepostprofile';$sourcePin=@($Plan.inputs|Where-Object path -CEQ $source);$raw=Get-WaterProbeArtifact $Plan.project $source
	if($sourcePin.Count -ne 1 -or !$raw -or $raw.sha256 -cne $sourcePin[0].sha256 -or $raw.bytes -cne $sourcePin[0].bytes){throw 'Authored typed profile payload changed'}
	$fileTime=(Get-Item -LiteralPath (Join-Path $Plan.project $source)).LastWriteTimeUtc.ToFileTimeUtc()
	if(!$IsWindows -or $fileTime -le 0 -or $b.lastModified -ne $fileTime){throw 'Derived importer timestamp differs from real source FILETIME'}
	$compiled=Get-WaterProbeArtifact (Join-Path $Plan.project 'Build/Assets') $b.compiledPath
	if(!$compiled -or (& $canonical (Read-WaterProbeJson (Join-Path $Plan.project $source))) -cne (& $canonical (Read-WaterProbeJson (Join-Path $Plan.project ('Build/Assets/'+$b.compiledPath))))){throw 'Actual cooked profile semantics differ from pinned authored payload'}
	# Reuse the unchanged validator for every other pinned input, including all
	# original Pool metadata, every scene/physics input, and ProjectSettings.
	$filtered=$Plan.Clone();$filtered.inputs=@($Plan.inputs|Where-Object path -CNE $relative)
	$module=Import-Module (Join-Path $Plan.tools 'WaterControlGeneratedInputs.psm1') -PassThru
	$shared=& $module {param($p) Test-WaterControlGeneratedInputs -Plan $p -OriginalProjectRoot (Join-Path $p.fixture 'project') -WaterToolRoot $p.tools} $filtered
	if(!$shared.authoredInputsPreserved -or !$shared.rawSourcesUnchanged -or $shared.issues.Count){throw 'Original shared input normalization was not independently qualified'}
	return @{grade='ObservedOwnedImportWithExactDerivedProfileNormalization';originalGrade=$Preparation.grade;originalFailure=$Preparation.failure;before=$pin[0];after=(Get-WaterProbeArtifact $Plan.project $relative);source=$raw;sourceFileTime=[string]$fileTime;compiled=$compiled;changedJsonPaths=@('/lastModified');sharedValidation=$shared;scope='Only exact importer timestamp/formatting normalization; authored pins unchanged'}
}

Export-ModuleMember -Function Set-WaterTemporalHighContrastFixture,Resolve-WaterTemporalImportNormalization
