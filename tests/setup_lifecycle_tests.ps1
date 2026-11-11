# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param([string]$LauncherDir='')
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
. (Join-Path $repo 'scripts/Setup-Helpers.ps1')
if(-not $LauncherDir){$LauncherDir=Join-Path $repo 'outputs/appliance-release'}
$nativeHelper=Join-Path $LauncherDir 'xone-background.exe'
$fixtureExe=Join-Path $LauncherDir 'runtime-state-tests.exe'
$fixture=Join-Path $repo ('work/lifecycle test '+[guid]::NewGuid().ToString('N'))
$installed=Join-Path $fixture 'installed'
$preview=Join-Path $fixture 'Preview/B'
$other=Join-Path $fixture 'other'
$script:active=@()
$script:mockDenied=$false
$script:mockAdapterBusy=$false
$script:mockService='mt7612US'
$script:ignoredFixturePid=0
$script:helperCalls=[Collections.Generic.List[string]]::new()
$session=[Diagnostics.Process]::GetCurrentProcess().SessionId
$adapterId='USB\VID_045E&PID_02FE\TEST'
function Check($Condition,[string]$Message){if(-not $Condition){throw $Message}}
function Reject([scriptblock]$Operation,[string]$Message){
    try{& $Operation | Out-Null}catch{
        Check ($_.Exception.Message -like "*$Message*") ("Unexpected error: "+$_.Exception.Message)
        return $_.Exception.Message
    }
    throw "Expected refusal: $Message"
}
function Get-CimInstance($ClassName,$Filter,$ErrorAction){
    if($mockDenied){return @{Name='xone-background.exe';ProcessId=4321;ExecutablePath=$null}}
    # Limit all process tests to our synthetic executables.
    CimCmdlets\Get-CimInstance $ClassName -Filter $Filter -ErrorAction Stop |
        Where-Object {$_.ExecutablePath -and $_.ExecutablePath.StartsWith($fixture+'\',[StringComparison]::OrdinalIgnoreCase) -and
            $_.ProcessId -ne $script:ignoredFixturePid}
}
function Invoke-XoneSetupRuntimeHelper([string]$Helper,[string[]]$Arguments){
    $script:helperCalls.Add($Arguments[0])
    if($Arguments[0] -eq '--setup-check-adapter'){
        if($mockAdapterBusy){throw 'Synthetic WinUSB sharing violation'}
        return
    }
    $details=(& $Helper @Arguments | Out-String).Trim()
    if($LASTEXITCODE){throw $details}
}
function Get-XonePreviousInstallation($Root){}
function Resolve-XoneAdapterInstance($InstanceId){return $adapterId}
function Get-XoneDeviceService($InstanceId){return $mockService}
function Start-FixtureHost($Root,$Mode){
    $start=[Diagnostics.ProcessStartInfo]::new()
    $start.FileName=Join-Path $Root 'outputs/xone-background.exe'
    $start.Arguments='--setup-fixture "'+$Root+'" '+$Mode
    $start.UseShellExecute=$false
    $start.CreateNoWindow=$true
    $start.RedirectStandardOutput=$true
    $process=[Diagnostics.Process]::Start($start)
    $script:active+=,$process
    $ready=$process.StandardOutput.ReadLineAsync()
    Check ($ready.Wait(5000) -and $ready.Result -eq 'READY') 'Synthetic runtime did not become ready'
    return $process
}
try{
    foreach($root in @($installed,$preview,$other)){
        [void][IO.Directory]::CreateDirectory((Join-Path $root 'outputs'))
        foreach($name in @('xone-background.exe','xone-probe-cpp.exe')){
            Copy-Item -LiteralPath $fixtureExe -Destination (Join-Path $root ('outputs/'+$name))
        }
    }
    [IO.File]::WriteAllText((Join-Path $fixture 'Preview/preview-manifest.json'),'{}')
    Invoke-XoneSetupPreflight $installed $nativeHelper
    Check (($helperCalls -join ',') -eq '--setup-check-adapter') 'Idle installation tried to stop a runtime'
    $installedHost=Start-FixtureHost $installed idle
    Invoke-XoneSetupPreflight $installed $nativeHelper
    Check ($installedHost.HasExited -and $installedHost.ExitCode -eq 0) 'Installed host did not stop gracefully'
    $previewHost=Start-FixtureHost $preview normal
    $pair=@(Get-XoneSetupProcesses)
    Check ($pair.Count -eq 2) 'CIM did not identify the synthetic host and radio'
    $hostRow=$pair | Where-Object IsHost
    $radioRow=$pair | Where-Object {-not $_.IsHost}
    [void](Reject {Invoke-XoneSetupRuntimeHelper $nativeHelper @('--setup-stop',$hostRow.Path,$hostRow.Pid,($hostRow.StartTicks+1),$radioRow.Pid,$radioRow.StartTicks)} 'identity changed')
    Check (-not $previewHost.HasExited) 'A reused identity stopped the Preview'
    $unowned=Start-FixtureHost $other idle
    [void](Reject {Invoke-XoneSetupPreflight $installed $nativeHelper} 'ownership is ambiguous')
    Check (-not $unowned.HasExited -and -not $previewHost.HasExited) 'Competing processes were stopped'
    # Shut down only the fixture through its own IPC so preflight can retry.
    & $nativeHelper --setup-stop (Join-Path $other 'outputs/xone-background.exe') $unowned.Id ($unowned.StartTime.ToUniversalTime().Ticks) 0 0 | Out-Null
    Check ($LASTEXITCODE -eq 0) 'Fixture cleanup did not complete'
    Invoke-XoneSetupPreflight $installed $nativeHelper
    Check ($previewHost.HasExited -and $previewHost.ExitCode -eq 0 -and -not @(Get-XoneSetupProcesses).Count) 'External Preview did not finish host and radio cleanup'
    $script:mockDenied=$true
    [void](Reject {Invoke-XoneSetupPreflight $installed $nativeHelper} 'Cannot inspect')
    $script:mockDenied=$false
    $script:mockAdapterBusy=$true
    [void](Reject {Invoke-XoneSetupPreflight $installed $nativeHelper} 'Adapter ownership check failed')
    $script:mockAdapterBusy=$false
    $script:mockService='WinUSB'
    [void][IO.Directory]::CreateDirectory((Join-Path $installed 'work'))
    $binding=Join-Path $installed 'work/binding-state.json'
    [IO.File]::WriteAllText($binding,'invalid metadata')
    $hash=(Get-FileHash -LiteralPath $binding).Hash
    [void](Reject {Invoke-XoneSetupPreflight $installed $nativeHelper} 'Recovery validation failed')
    Check ((Get-FileHash -LiteralPath $binding).Hash -eq $hash -and -not [IO.File]::Exists($binding+'.lock')) 'Read-only recovery preflight modified the recovery tree'
    $namesake=Start-FixtureHost $other unowned
    [void](Reject {Invoke-XoneSetupPreflight $installed $nativeHelper} 'Cannot open runtime IPC')
    Check (-not $namesake.HasExited) 'An unrelated namesake was stopped'
    $script:ignoredFixturePid=$namesake.Id
    $failedHost=Start-FixtureHost $installed host-fails
    [void](Reject {Invoke-XoneSetupPreflight $installed $nativeHelper} 'without confirming successful runtime cleanup')
    Check ($failedHost.HasExited -and $failedHost.ExitCode -ne 0) 'Host failure was not propagated'
    $hungHost=Start-FixtureHost $preview hung
    $errorText=Reject {Invoke-XoneSetupPreflight $installed $nativeHelper} 'radio did not exit'
    Check ($errorText.Contains($preview) -and $errorText.Contains('P6 Preview') -and -not $hungHost.HasExited -and @(Get-XoneSetupProcesses).Count -eq 2) 'Hung Preview was not identified or was forcibly stopped'
    Write-Output 'PASS idle, installed host, external Preview, PID reuse, competing owners, unowned namesake, denied inspection, busy adapter, invalid recovery, failed host cleanup and hung radio; synthetic processes only'
}finally{
    foreach($process in $active){
        if(-not $process.WaitForExit(27000)){throw 'Synthetic runtime did not expire'}
        $process.Dispose()
    }
    $resolved=[IO.Path]::GetFullPath($fixture)
    $boundary=[IO.Path]::GetFullPath((Join-Path $repo 'work'))+'\'
    if(-not $resolved.StartsWith($boundary,[StringComparison]::OrdinalIgnoreCase)){throw 'Cleanup outside work refused'}
    Remove-Item -LiteralPath $resolved -Recurse -Force
}
