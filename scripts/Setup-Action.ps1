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
$taskErrorPath=$ResultPath+'.error.txt'
$script:XoneSetupStage=$Action
$taskResult=[ordered]@{Success=$false;Action=$Action;Stage=$Action;Error=$null;ProcessBitness=([IntPtr]::Size*8)}
try{
    if($ResultPath){
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent ([IO.Path]::GetFullPath($ResultPath))))
        if([IO.File]::Exists($taskErrorPath)){[IO.File]::Delete($taskErrorPath)}
    }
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
            if(-not $setup){throw 'Adapter setup did not report its result. Run Setup again.'}
            if($preferences.AutoStart -and -not $setup.StockMode){& (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Enable -NoStart}
            else{& (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Disable}
            # Give the unelevated wizard one fixed token, without parsing JSON in Pascal.
            $outcome=if($setup.StockMode){'stock'}elseif($setup.ReconnectRequired){'reconnect'}else{'ready'}
            if($ResultPath){[IO.File]::WriteAllText($ResultPath+'.state.txt',$outcome,[Text.Encoding]::ASCII)}
        }
        {$_ -in @('Discover','Enroll')} {
            $legacy=Join-Path $PSScriptRoot 'Legacy-Discovery.ps1'
            if(-not [IO.File]::Exists($legacy) -or [IO.File]::Exists((Join-Path $taskRoot 'outputs/runtime-capabilities.json'))){
                throw 'The installed bridge discovers supported devices automatically. Use the pairing buttons to add a device.'
            }
            . $legacy
            if($Action -eq 'Enroll'){Add-XoneApplicationDevice $taskRoot $InstanceId $Profile}
            else{Invoke-XoneLegacyDiscovery $taskRoot $InstanceId $DiscoveryPath}
        }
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
            if($AfterSetup){
                $setup=Read-XoneJson (Join-Path $taskRoot 'work/application-setup.json')
                if(-not $setup){throw 'Adapter setup did not report its result. Run Setup again.'}
                if($setup.StockMode -or $setup.ReconnectRequired -or (Test-Path -LiteralPath (Join-Path $taskRoot 'work/setup-restart-required.json'))){break}
                Assert-XoneSetupIdle (Join-Path $taskRoot 'outputs/xone-background.exe') $taskRoot
            }
            $usbip=Get-XoneUsbipStatus
            if(-not $usbip.Ready){throw 'Prepare USBip before starting the bridge.'}
            if(-not (Test-XoneFirmware $taskRoot)){throw 'Prepare the adapter firmware first.'}
            & (Join-Path $PSScriptRoot 'Set-AutomaticBridge.ps1') -Mode Start
            # Automatic discovery starts with an empty device list.
            $configuration=Read-XoneDeviceConfig (Join-Path $taskRoot 'config/devices.local.json') -AllowEmpty
            if(-not $configuration.Devices.Count){break}
            $deadline=(Get-Date).AddSeconds(20)
            do{
                Start-Sleep -Milliseconds 200
                $state=Read-XoneJson (Join-Path $taskRoot 'work/usb-gip-running.json')
                if($state -and $state.Error){throw $state.Error}
            }while((Get-Date) -lt $deadline -and (-not $state -or -not (Test-XoneProcess $state.Radio)))
            if(-not $state -or -not (Test-XoneProcess $state.Radio)){throw 'The bridge did not become ready. Check the adapter and try Start xone Wireless again.'}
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
    }
    $taskResult.Success=$true
}catch{$taskResult.Error=$_.Exception.Message;Write-Output $taskResult.Error}
finally{
    $taskResult.Stage=$script:XoneSetupStage
    if($ResultPath){
        # A short-lived reply for Setup or the mode switch, even on helper-load failure.
        try{
            [IO.File]::WriteAllText($ResultPath,($taskResult | ConvertTo-Json -Depth 6),[Text.UTF8Encoding]::new($false))
            if(-not $taskResult.Success){[IO.File]::WriteAllText($taskErrorPath,('Stage: '+$taskResult.Stage+"`r`n"+$taskResult.Error),[Text.UTF8Encoding]::new($true))}
        }catch{$taskResult.Success=$false;Write-Output ('Could not return the setup result. '+$_.Exception.Message)}
    }
}
if(-not $taskResult.Success){exit 1}
