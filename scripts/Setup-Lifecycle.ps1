# SPDX-License-Identifier: GPL-2.0-or-later
# Setup's process checks work even if the previous application payload is incomplete.
function Get-XoneSetupProcesses {
    $filter="Name = 'xone-background.exe' OR Name = 'xone-probe-cpp.exe' OR Name = 'xone-probe.exe' OR Name = 'xone-native.exe' OR Name = 'python.exe' OR Name = 'pythonw.exe'"
    try{$candidates=Get-CimInstance Win32_Process -Filter $filter -ErrorAction Stop}
    catch{throw ('Cannot enumerate xone runtime processes: '+$_.Exception.Message)}
    foreach($candidate in $candidates){
        $command=[string]$candidate.CommandLine
        if($candidate.Name -in @('python.exe','pythonw.exe') -and $command -notmatch '(?i)xone[_-]probe\.py\b'){continue}
        $processId=$candidate.ProcessId
        $path=$candidate.ExecutablePath
        if(-not $path -or -not $command -or -not $candidate.CreationDate){
            throw "Cannot inspect $($candidate.Name) (PID $processId). Close the runtime in its own Windows session and retry. Path: $path"
        }
        $arguments=($command -replace '^\s*(?:"[^"]+"|\S+)\s*','').Trim()
        $isHost=$candidate.Name -eq 'xone-background.exe'
        if($isHost -and $arguments -match '^--(?:status|stop|validate-config|setup-check-adapter|setup-stop)(?:\s|$)'){continue}
        if(-not $isHost -and $arguments -notmatch '(?:^|\s)(?:run|controller-test|radio-test)(?:\s|$)'){continue}
        $process=Get-Process -Id $processId -ErrorAction SilentlyContinue
        if(-not $process){continue}
        try{
            $startTicks=$process.StartTime.ToUniversalTime().Ticks
            # CIM carries microseconds; GetProcessTimes carries 100 ns ticks.
            if($process.Path -ne $path -or [math]::Abs($startTicks-$candidate.CreationDate.ToUniversalTime().Ticks) -ge 10){
                throw 'Process image or creation time changed.'
            }
        }catch{throw "Cannot verify $path (PID $processId). Close that runtime and retry. $($_.Exception.Message)"}
        finally{$process.Dispose()}
        [pscustomobject]@{Pid=$processId;StartTicks=$startTicks;Path=$path;SessionId=$candidate.SessionId;
            ParentPid=$candidate.ParentProcessId;IsHost=$isHost;Name=$candidate.Name}
    }
}

function Invoke-XoneSetupRuntimeHelper([string]$Helper,[string[]]$Arguments){
    $details=(& $Helper @Arguments | Out-String).Trim()
    if($LASTEXITCODE -ne 0){throw "Runtime helper failed (exit $LASTEXITCODE). $details"}
}

function Get-XoneSetupRuntimeDescription($Process,[string]$Root){
    $directory=Split-Path -Parent $Process.Path
    if($directory -eq (Join-Path $Root 'outputs')){$kind='Installed xone runtime'}
    elseif((Split-Path -Leaf (Split-Path -Parent $directory)) -eq 'B' -and
           [IO.File]::Exists((Join-Path $directory '../../preview-manifest.json'))){$kind='P6 Preview'}
    else{$kind='External xone runtime or unverified process'}
    return "$kind (PID $($Process.Pid)): $($Process.Path)"
}

function Assert-XoneSetupIdle([string]$Helper,[string]$Root){
    $remaining=@(Get-XoneSetupProcesses)
    if($remaining.Count){
        $paths=($remaining | ForEach-Object {Get-XoneSetupRuntimeDescription $_ $Root}) -join [Environment]::NewLine
        throw "A runtime is still active. Close it using its own stop control or the verified host's --stop command, then retry.`r`n$paths"
    }
    try{Invoke-XoneSetupRuntimeHelper $Helper @('--setup-check-adapter')}
    catch{throw "Adapter ownership check failed. Close other adapter tools and retry. $($_.Exception.Message)"}
}

function Stop-XoneSetupRuntime([string]$Helper,[string]$Root){
    $running=@(Get-XoneSetupProcesses)
    if(-not $running.Count){return}
    $paths=($running | ForEach-Object {Get-XoneSetupRuntimeDescription $_ $Root}) -join [Environment]::NewLine
    $hosts=@($running | Where-Object IsHost)
    $radios=@($running | Where-Object {-not $_.IsHost})
    $session=[Diagnostics.Process]::GetCurrentProcess().SessionId
    $guidance="Use the verified runtime's own stop control or its xone-background.exe --stop in the same Windows session. Wait for host and radio to exit, then retry Setup."
    if($hosts.Count -ne 1 -or $radios.Count -gt 1 -or @($running | Where-Object SessionId -ne $session).Count){
        throw "Runtime ownership is ambiguous or belongs to another Windows session. $guidance`r`n$paths"
    }
    $runtimeHost=$hosts[0]
    $radioId=0;$radioTicks=0
    if($radios.Count){
        $radio=$radios[0]
        $expected=Join-Path (Split-Path -Parent $runtimeHost.Path) 'xone-probe-cpp.exe'
        if($radio.ParentPid -ne $runtimeHost.Pid -or $radio.Path -ne $expected -or $radio.StartTicks -lt $runtimeHost.StartTicks){
            throw "The radio does not belong to the observed host. $guidance`r`n$paths"
        }
        $radioId=$radio.Pid;$radioTicks=$radio.StartTicks
    }
    try{Invoke-XoneSetupRuntimeHelper $Helper @('--setup-stop',$runtimeHost.Path,$runtimeHost.Pid,$runtimeHost.StartTicks,$radioId,$radioTicks)}
    catch{throw "Graceful runtime shutdown could not be verified. $guidance`r`n$paths`r`n$($_.Exception.Message)"}
}

function Invoke-XoneSetupPreflight([string]$Root,[string]$Helper,[switch]$CheckOnly){
    Assert-XonePanelClosed $Root
    if(-not $CheckOnly){Stop-XoneSetupRuntime $Helper $Root}
    Assert-XoneSetupIdle $Helper $Root
    if($CheckOnly){return}

    $script:XoneSetupStage='RecoveryPreflight'
    $preferences=Read-XoneJson (Join-Path $Root 'config/app.local.json')
    if($preferences -and $preferences.OwnerSid -ne [Security.Principal.WindowsIdentity]::GetCurrent().User.Value){
        throw 'Run Setup as the Windows user who installed xone Wireless.'
    }
    $previous=Get-XonePreviousInstallation $Root
    $recoveryRoot=if($previous){$previous.Root}else{$Root}
    if($previous){Assert-XonePanelClosed $recoveryRoot}
    $configPath=Join-Path $recoveryRoot 'config/devices.local.json'
    $config=if(Test-Path -LiteralPath $configPath){Read-XoneDeviceConfig $configPath -AllowEmpty}
    $adapter=Resolve-XoneAdapterInstance $config.AdapterInstanceId
    $service=Get-XoneDeviceService $adapter
    if($service -and $service -notin @('WinUSB',(Get-XoneAdapterPackage $adapter).Service)){
        throw "Adapter $adapter uses unexpected driver service $service."
    }
    $bindingPath=Join-Path $recoveryRoot 'work/binding-state.json'
    try{
        if((Test-Path -LiteralPath $bindingPath) -or $service -eq 'WinUSB' -or $previous){
            [void](Sync-XoneRecoveryState $recoveryRoot $adapter -ReadOnly)
        }
        if($previous -and (Test-Path -LiteralPath (Join-Path $Root 'work/binding-state.json'))){
            [void](Sync-XoneRecoveryState $Root $adapter -ReadOnly)
        }
    }catch{throw "Recovery validation failed for adapter $adapter. Keep binding-state.json and the original driver backup. $($_.Exception.Message)"}
}
