# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$IsccPath,
      [ValidatePattern('^\d+\.\d+\.\d+(?:-[a-z0-9.-]+)?$')][string]$Version='',[switch]$SkipBuild,[string]$LauncherDir='',
      [switch]$EnableDiagnostics)
$ErrorActionPreference='Stop'
$taskRoot=Split-Path -Parent $PSScriptRoot
$taskVersionHeader=Get-Content -LiteralPath (Join-Path $taskRoot 'assets/branding/version.h') -Raw
$taskVersionMatch=[regex]::Match($taskVersionHeader,'(?m)^#define XONE_VERSION "([^"]+)"')
if(-not $taskVersionMatch.Success){throw 'Missing runtime version in version.h.'}
if(-not $Version){$Version=$taskVersionMatch.Groups[1].Value}
if($Version -cne $taskVersionMatch.Groups[1].Value){throw 'The installer version must match the runtime version in version.h.'}
$taskSuffix=if($EnableDiagnostics){'-Diagnostic'}else{''}
$taskLauncherDir=if($LauncherDir){[IO.Path]::GetFullPath($LauncherDir)}elseif($EnableDiagnostics){Join-Path $taskRoot 'outputs/appliance-diagnostic'}else{Join-Path $taskRoot 'outputs/appliance-release'}
if(-not $SkipBuild){
    $taskBuildMode=if($EnableDiagnostics){'--diagnostics'}else{'--release'}
    & (Join-Path $PSScriptRoot 'Build-Appliance.cmd') $taskBuildMode $taskLauncherDir
    if($LASTEXITCODE -ne 0){throw 'C++ background build failed.'}
}
$taskArchives=@(& (Join-Path $PSScriptRoot 'Package-Release.ps1') -Version $Version -LauncherDir $taskLauncherDir -EnableDiagnostics:$EnableDiagnostics)
$taskStem='xone-windows-wireless-'+$Version+$taskSuffix
$taskDist=Join-Path $taskRoot $(if($EnableDiagnostics){'dist/diagnostic'}else{'dist'})
$taskStage=Join-Path $taskDist ($taskStem+'-windows-x64')
$taskInnoArgs=@(('/DAppVersion='+$Version),('/DStageDir='+$taskStage),('/O'+$taskDist))
if($EnableDiagnostics){$taskInnoArgs+='/DBuildSuffix=-Diagnostic'}
& $IsccPath @taskInnoArgs (Join-Path $taskRoot 'installer/xone-windows-wireless.iss')
if($LASTEXITCODE -ne 0){throw 'Inno Setup compilation failed.'}
$taskInstaller=Join-Path $taskDist ($taskStem+'-Setup-x64.exe')
$taskArtifacts=@($taskInstaller)+$taskArchives
$taskChecksums=Join-Path $taskDist ('SHA256SUMS-'+$Version+$taskSuffix+'.txt')
$taskLines=foreach($taskFile in $taskArtifacts){
    (Get-FileHash -LiteralPath $taskFile -Algorithm SHA256).Hash.ToLowerInvariant()+'  '+[IO.Path]::GetFileName($taskFile)
}
$taskLines | Set-Content -LiteralPath $taskChecksums -Encoding Ascii
$taskArtifacts
$taskChecksums
