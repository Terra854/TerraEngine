#requires -Version 7.4
# Pure file/protocol checks from the ACTUAL collector functions. No process,
# listener, MCP tool, clock controller, editor or native capture is executed.
Set-StrictMode -Version Latest;$ErrorActionPreference='Stop'
$source=Join-Path $PSScriptRoot 'WaterCoastCapture.ps1';$tokens=$null;$errors=$null;$ast=[Management.Automation.Language.Parser]::ParseFile($source,[ref]$tokens,[ref]$errors)
if($errors.Count){throw ($errors|Out-String)}
foreach($name in @('Need','Read','Write-CoastInput')){$functions=@($ast.FindAll({param($n)$n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -ceq $name},$true));if($functions.Count -ne 1){throw 'Function scope changed'};. ([ScriptBlock]::Create($functions[0].Extent.Text))}
$lane=Join-Path ([IO.Path]::GetTempPath()) ('TerraEngine-CoastProtocol-'+[guid]::NewGuid().ToString('N'));$null=[IO.Directory]::CreateDirectory($lane)
try{
	Write-CoastInput 'request.json' @{requestId='1';targetSeconds=3.1;observed=$false};$a=Read (Join-Path $lane 'request.json');Need ($a.requestId -ceq '1' -and $a.targetSeconds -eq 3.1 -and $a.observed -is [bool] -and !$a.observed) 'Actual request bytes/typed values changed'
	Write-CoastInput 'request.json' @{requestId='2';targetSeconds=9.9};$b=Read (Join-Path $lane 'request.json');Need ($b.requestId -ceq '2' -and $b.targetSeconds -eq 9.9) 'Atomic next request not visible'
	Need (@(Get-ChildItem $lane -File).Count -eq 1) 'Atomic helper left temporary generations'
	Write-Output '3 actual collector parser/file protocol checks PASS; no native execution'
}finally{Remove-Item -LiteralPath (Join-Path $lane 'request.json') -Force -ErrorAction SilentlyContinue;[IO.Directory]::Delete($lane,$false)}
