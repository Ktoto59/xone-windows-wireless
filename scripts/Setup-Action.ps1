# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param([Parameter(Mandatory=$true)][ValidateSet('Prepare','Bind','Restore','Remove','Upgrade','Preflight','PreflightCheck','Start','Stop','SwitchToBridge','SwitchToStock','Discover','AutomaticEnable','AutomaticDisable','AutomaticSetup','UseCpp','UsePython','Configure','Enroll','InitializePreferences','ConfigureStartup')][string]$Action,
      [string]$InstanceId='',[string]$ResultPath='',[string]$DiscoveryPath='',[string]$Profile='',
      [ValidateSet('on','off')][string]$Startup='on',[switch]$AfterSetup,[string]$InstallationRoot='')
if([Environment]::Is64BitOperatingSystem -and -not [Environment]::Is64BitProcess){
    # An x86 installer/shell can launch x86 PowerShell even on x64 Windows.
    # Relaunch before dependency discovery, module imports or driver operations.
    $taskNativePowerShell=Join-Path $env:windir 'Sysnative/WindowsPowerShell/v1.0/powershell.exe'
    $taskNativeArguments=@('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',$PSCommandPath)
    foreach($taskParameter in $PSBoundParameters.GetEnumerator()){
        if($taskParameter.Value -is [Management.Automation.SwitchParameter]){
            if($taskParameter.Value.IsPresent){$taskNativeArguments+=('-'+$taskParameter.Key)}
        }else{
            $taskNativeArguments+=('-'+$taskParameter.Key)
            $taskNativeArguments+=[string]$taskParameter.Value
        }
    }
    & $taskNativePowerShell @taskNativeArguments
    exit $LASTEXITCODE
}
$ErrorActionPreference='Stop'
$taskRoot=Split-Path -Parent $PSScriptRoot
if(-not $ResultPath){$ResultPath=Join-Path $taskRoot ('work/setup-'+$Action+'.json')}
$taskErrorPath=$ResultPath+'.error.txt'
$taskTranscriptPath=$ResultPath+'.log'
$taskTranscriptStarted=$false
$script:XoneSetupStage=$Action
$taskResult=[ordered]@{Success=$false;Action=$Action;Stage=$Action;Error=$null;ProcessBitness=([IntPtr]::Size*8);UpdatedUtc=$null}
try{
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent ([IO.Path]::GetFullPath($ResultPath))))
    if([IO.File]::Exists($taskErrorPath)){[IO.File]::Delete($taskErrorPath)}
    # Maintenance only: the transcript is local and is never part of a release.
    try{Start-Transcript -LiteralPath $taskTranscriptPath -Force | Out-Null;$taskTranscriptStarted=$true}catch{}
    . (Join-Path $PSScriptRoot 'Setup-Helpers.ps1')
    switch($Action){
        {$_ -in @('Preflight','PreflightCheck')} {
            if(-not $InstallationRoot -or -not [IO.Path]::IsPathRooted($InstallationRoot)){throw 'Setup did not provide a valid installation path.'}
            $script:XoneSetupStage='RuntimePreflight'
            Invoke-XoneSetupPreflight ([IO.Path]::GetFullPath($InstallationRoot).TrimEnd('\')) (Join-Path $PSScriptRoot 'xone-background.exe') -CheckOnly:($Action -eq 'PreflightCheck')
        }
        InitializePreferences {
            $path=Join-Path $taskRoot 'config/app.local.json'
            $owner=[Security.Principal.WindowsIdentity]::GetCurrent().User.Value
            $preferences=Read-XoneJson $path
            if(-not $preferences){$preferences=[pscustomobject]@{Version=1;OwnerSid=$owner}}
            if($preferences.OwnerSid -ne $owner){throw 'Run Setup as the Windows user who installed xone Wireless.'}
            $preferences | Add-Member -NotePropertyName AutoStart -NotePropertyValue ($Startup -eq 'on') -Force
            Write-XoneJson $path $preferences
        }
        Prepare {Initialize-XonePrerequisites $taskRoot}
        Configure {$taskResult.ReconnectRequired=(Initialize-XoneApplication $taskRoot $InstanceId).ReconnectRequired}
        AutomaticSetup {
            $script:XoneSetupStage='VerifyRuntimeIdle'
            Assert-XoneSetupIdle (Join-Path $taskRoot 'outputs/xone-background.exe') $taskRoot
            $script:XoneSetupStage='PreviousInstallation'
            Move-XonePreviousInstallation $taskRoot
            $script:XoneSetupStage='AdapterSetup'
            $setup=Initialize-XoneApplication $taskRoot $InstanceId -AllowPendingRestart -PreserveStockMode -RuntimePreflightCompleted
            $taskResult.ReconnectRequired=$setup.ReconnectRequired
            $taskResult.StockMode=$setup.StockMode
        }
        ConfigureStartup {
            $script:XoneSetupStage='StartupRegistration'
            $preferences=Read-XoneJson (Join-Path $taskRoot 'config/app.local.json')
            if(-not $preferences -or $preferences.AutoStart -isnot [bool]){throw 'Installation startup preferences are missing or invalid.'}
            $setup=Read-XoneJson (Join-Path $taskRoot 'work/application-setup.json')
            if($preferences.AutoStart -and -not $setup.StockMode){& (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Enable -NoStart}
            else{& (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Disable}
        }
        Enroll {Add-XoneApplicationDevice $taskRoot $InstanceId $Profile}
        Bind {
            Stop-XoneManagedBridge $taskRoot;Assert-XoneRadioIdle
            if(-not (Test-XoneFirmware $taskRoot)){throw 'Prepare the dependencies and firmware first.'}
            & (Join-Path $PSScriptRoot 'Switch-WinUSB.ps1') -Mode Bind -InstanceId $InstanceId
        }
        Restore {
            Stop-XoneManagedBridge $taskRoot;Assert-XoneRadioIdle
            & (Join-Path $PSScriptRoot 'Switch-WinUSB.ps1') -Mode Restore -InstanceId $InstanceId
        }
        Remove {& (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Disable;Restore-XoneForRemoval $taskRoot}
        Upgrade {Assert-XonePanelClosed $taskRoot;Stop-XoneManagedBridge $taskRoot;Assert-XoneRadioIdle}
        Start {
            if($AfterSetup -and (Read-XoneJson (Join-Path $taskRoot 'work/application-setup.json')).StockMode){break}
            if($AfterSetup){Assert-XoneSetupIdle (Join-Path $taskRoot 'outputs/xone-background.exe') $taskRoot}
            $usbip=Get-XoneUsbipStatus
            if(-not $usbip.Ready){throw 'Prepare USBip before starting the bridge.'}
            if(-not (Test-XoneFirmware $taskRoot)){throw 'Prepare the adapter firmware first.'}
            & (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Start
            # A fresh installation has no profiles until the first Add device.
            # Its supervisor is ready to wait; a radio process is not needed yet.
            $configuration=Read-XoneDeviceConfig (Join-Path $taskRoot 'config/devices.local.json') -AllowEmpty
            if(-not $configuration.Devices.Count){break}
            $deadline=(Get-Date).AddSeconds(20)
            do{
                Start-Sleep -Milliseconds 200
                $state=Read-XoneJson (Join-Path $taskRoot 'work/usb-gip-running.json')
                if($state -and $state.Error){throw $state.Error}
            }while((Get-Date) -lt $deadline -and (-not $state -or -not (Test-XoneProcess $state.Radio)))
            if(-not $state -or -not (Test-XoneProcess $state.Radio)){throw 'The bridge did not become ready. Inspect the work logs.'}
        }
        Stop {Stop-XoneManagedBridge $taskRoot}
        {$_ -in @('SwitchToBridge','SwitchToStock')} {
            . (Join-Path $PSScriptRoot 'Mode-Helpers.ps1')
            $mode=if($Action -eq 'SwitchToBridge'){'Bridge'}else{'Stock'}
            $taskResult.AdapterMode=Set-XoneAdapterMode $taskRoot $mode $InstanceId
        }
        {$_ -in @('UseCpp','UsePython')} {
            $backend=if($Action -eq 'UseCpp'){'cpp'}else{'python'}
            if($backend -eq 'cpp' -and -not (Test-Path -LiteralPath (Join-Path $taskRoot 'outputs/xone-probe-cpp.exe'))){throw 'Build or install the C++ bridge first.'}
            [void](Read-XoneDeviceConfig (Join-Path $taskRoot 'config/devices.local.json'))
            Stop-XoneManagedBridge $taskRoot
            Set-XoneBridgeBackend $taskRoot $backend
            & (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Start
        }
        AutomaticEnable {& (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Enable}
        AutomaticDisable {& (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Disable}
        Discover {
            Stop-XoneManagedBridge $taskRoot;Assert-XoneRadioIdle
            $InstanceId=Resolve-XoneAdapterInstance $InstanceId
            if((Get-PnpDeviceProperty -InstanceId $InstanceId -KeyName DEVPKEY_Device_Service).Data -ne 'WinUSB'){throw 'Select WinUSB and reconnect the adapter first.'}
            $stop=Join-Path $taskRoot 'work/discovery.stop'
            if(Test-Path -LiteralPath $stop){Remove-Item -LiteralPath $stop}
            if(-not $DiscoveryPath){throw 'Discovery requires a private output path.'}
            # The controller-test mode observes associations for all tested models.
            # Do not capture packet payloads or enable virtual outputs here.
            & (Join-Path $taskRoot 'outputs/xone-probe.exe') controller-test --instance $InstanceId --firmware (Join-Path $taskRoot 'work/firmware/FW_ACC_00U.bin') --seconds 90 --stop-file $stop *> $DiscoveryPath
            if($LASTEXITCODE -notin @(0,3)){throw ('Radio discovery failed (code '+$LASTEXITCODE+'). Inspect the private discovery log.')}
        }
    }
    $taskResult.Success=$true
}catch{$taskResult.Error=$_.Exception.Message;Write-Output $taskResult.Error}
finally{
    $taskResult.Stage=$script:XoneSetupStage
    $taskResult.UpdatedUtc=[datetime]::UtcNow.ToString('o')
    if($taskTranscriptStarted){try{Stop-Transcript | Out-Null}catch{}}
    try{
        # Do not depend on helpers loading successfully to preserve an error.
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent ([IO.Path]::GetFullPath($ResultPath))))
        [IO.File]::WriteAllText($ResultPath,($taskResult | ConvertTo-Json -Depth 6),[Text.UTF8Encoding]::new($false))
        if(-not $taskResult.Success){[IO.File]::WriteAllText($taskErrorPath,('Stage: '+$taskResult.Stage+"`r`n"+$taskResult.Error),[Text.UTF8Encoding]::new($true))}
    }catch{$taskResult.Success=$false;Write-Output ('Could not save maintenance diagnostics: '+$_.Exception.Message)}
}
if(-not $taskResult.Success){exit 1}
