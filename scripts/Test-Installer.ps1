# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$IsccPath,
      [Parameter(Mandatory=$true)][string]$StageDir)
$ErrorActionPreference='Stop'
$taskRoot=Split-Path -Parent $PSScriptRoot
$taskStage=[IO.Path]::GetFullPath($StageDir)
$taskOutput=Join-Path $taskRoot 'work/installer-smoke'
$taskInstall=Join-Path $taskOutput ('app-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($taskOutput)
$taskManifest=Get-Content -LiteralPath (Join-Path $taskStage 'release-manifest.json') -Raw | ConvertFrom-Json
foreach($taskFile in $taskManifest.Files){
    $taskPath=Join-Path $taskStage $taskFile.Path
    if((Get-FileHash -LiteralPath $taskPath -Algorithm SHA256).Hash.ToLowerInvariant() -ne $taskFile.SHA256){throw ('Payload hash mismatch: '+$taskFile.Path)}
}
$taskForbidden=@(Get-ChildItem -LiteralPath $taskStage -Recurse -File | Where-Object {$_.Extension -in @('.py','.pyc','.bin','.log') -or $_.Name -match '\.local\.'})
if($taskForbidden.Count){throw 'Private/research payload was included'}
. (Join-Path $taskRoot 'scripts/Setup-Helpers.ps1')
if($taskManifest.MicrosoftDriversIncluded -ne $false -or $taskManifest.FirmwareIncluded -ne $false -or
   @(Get-ChildItem -LiteralPath $taskStage -Recurse -File -Filter '*.cab').Count){throw 'Microsoft driver or firmware payload in public package'}
$taskCapabilities=Get-Content -LiteralPath (Join-Path $taskStage 'outputs/runtime-capabilities.json') -Raw | ConvertFrom-Json
if($taskCapabilities.DefaultAudioProfile -ne 'P3' -or $taskCapabilities.PacketTrace -ne $false -or
   $taskCapabilities.DefaultHeadsetReceiveMode -cne 'low-latency' -or $taskCapabilities.AudioTelemetryEnabled -ne $false -or
   $taskCapabilities.AudioTrace -ne $false -or $taskCapabilities.DiagnosticJournal -ne $false){
    throw 'Expected P3 + low-latency production binaries with telemetry, journals and traces disabled'
}
if(@(Get-ChildItem -LiteralPath (Join-Path $taskStage 'outputs') -File -Filter '*.exe').Count -ne 3){throw 'Unexpected runtime executable count'}
Get-ChildItem -LiteralPath (Join-Path $taskStage 'scripts') -Filter '*.ps1' | ForEach-Object {
    $taskTokens=$null;$taskErrors=$null
    [void][Management.Automation.Language.Parser]::ParseFile($_.FullName,[ref]$taskTokens,[ref]$taskErrors)
    if($taskErrors.Count){throw ('PowerShell syntax error: '+$_.Name)}
}
$taskPreflightFixture=Join-Path $taskOutput 'smoke-preflight.ps1'
[IO.File]::WriteAllText($taskPreflightFixture,@'
param($Action,$InstallationRoot,$ResultPath)
if([IO.File]::Exists((Join-Path $InstallationRoot 'work/preflight.block'))){
    [IO.File]::WriteAllText($ResultPath+'.error.txt','Synthetic active Preview in a separate directory')
    exit 1
}
'@)
& $IsccPath '/DInstallerSmokeTest=1' ('/DSmokePreflightScript='+$taskPreflightFixture) ('/DAppVersion='+$taskManifest.Version) ('/DStageDir='+$taskStage) ('/O'+$taskOutput) (Join-Path $taskRoot 'installer/xone-windows-wireless.iss')
if($LASTEXITCODE -ne 0){throw 'Smoke installer compilation failed'}
$taskKey='HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{40E8C37A-1A80-41D6-A4BB-0578AD2B7A19}_is1'
if(Test-Path $taskKey){throw 'A previous smoke installation exists; inspect it before rerunning'}
$taskInstaller=Join-Path $taskOutput 'xone-installer-smoke.exe'
$taskProcess=Start-Process -FilePath $taskInstaller -ArgumentList ('/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /DIR="'+$taskInstall+'"') -WindowStyle Hidden -PassThru -Wait
if($taskProcess.ExitCode -ne 0){throw 'Smoke installation failed'}
$taskRegistered=Get-ItemProperty -LiteralPath $taskKey
if([IO.Path]::GetFullPath($taskRegistered.InstallLocation).TrimEnd('\') -ne [IO.Path]::GetFullPath($taskInstall).TrimEnd('\')){throw 'Unexpected smoke uninstall registration'}
if(-not $taskRegistered.DisplayIcon -or [IO.Path]::GetFullPath($taskRegistered.DisplayIcon.Trim('"')) -ne [IO.Path]::GetFullPath((Join-Path $taskInstall 'outputs/xone-background.exe'))){throw 'Installed apps icon does not reference the branded host'}
$taskStartMenu=Join-Path ([Environment]::GetFolderPath('Programs')) 'xone-windows-wireless-smoke'
$taskStartShortcut=Join-Path $taskStartMenu 'Start xone Wireless.lnk'
$taskStopShortcut=Join-Path $taskStartMenu 'Stop xone Wireless.lnk'
if(-not (Test-Path -LiteralPath $taskStartShortcut) -or -not (Test-Path -LiteralPath $taskStopShortcut)){throw 'Start/stop shortcuts are missing'}
$taskShell=New-Object -ComObject WScript.Shell
try{
    foreach($taskMode in @('Start','Stop')){
        $taskLink=$taskShell.CreateShortcut((Join-Path $taskStartMenu ($taskMode+' xone Wireless.lnk')))
        if([IO.Path]::GetFullPath($taskLink.TargetPath) -ne [IO.Path]::GetFullPath((Join-Path $env:windir 'System32/WindowsPowerShell/v1.0/powershell.exe'))){throw 'Mode shortcut does not use native Windows PowerShell'}
        if(-not $taskLink.Arguments.Contains((Join-Path $taskInstall 'scripts\Set-XoneMode.ps1')) -or -not $taskLink.Arguments.Contains('-Mode '+$taskMode) -or -not $taskLink.Arguments.Contains('-WindowStyle Hidden')){throw 'Mode shortcut does not invoke owned hidden switching'}
    }
}finally{[void][Runtime.InteropServices.Marshal]::ReleaseComObject($taskLink);[void][Runtime.InteropServices.Marshal]::ReleaseComObject($taskShell)}
foreach($taskFile in $taskManifest.Files){
    if((Get-FileHash -LiteralPath (Join-Path $taskInstall $taskFile.Path) -Algorithm SHA256).Hash.ToLowerInvariant() -ne $taskFile.SHA256){throw ('Installed payload differs: '+$taskFile.Path)}
}
if(Test-Path -LiteralPath (Join-Path $taskInstall 'work')){throw 'Smoke test executed runtime/driver hooks'}
if($taskRegistered.SmokeStartup -ne 'on' -or $taskRegistered.SmokeStartRequested -ne 1){throw 'Default startup/start-now selections were not applied'}
$taskPrivateFiles=@('config/paired-devices.local.json','config/devices.local.json','work/binding-state.json','work/driver-backup/recovery.fixture')
foreach($relative in $taskPrivateFiles){
    $path=Join-Path $taskInstall $relative
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $path))
    [IO.File]::WriteAllText($path,('smoke fixture '+$relative))
}
function Assert-SmokePrivateFiles {
    foreach($relative in $taskPrivateFiles){
        if([IO.File]::ReadAllText((Join-Path $taskInstall $relative)) -ne ('smoke fixture '+$relative)){
            throw ('Private fixture was changed: '+$relative)
        }
    }
}
$taskPartialFile=Join-Path $taskInstall 'scripts/Setup-Action.ps1'
$taskMissingFile=Join-Path $taskInstall 'scripts/Repair-XoneRecovery.ps1'
$taskBlocker=Join-Path $taskInstall 'work/preflight.block'
$taskRefusalLog=Join-Path $taskOutput 'blocked-upgrade.log'
[IO.File]::WriteAllText($taskPartialFile,'throw "Previous setup action must never run during preflight"')
$taskPartialHash=(Get-FileHash -LiteralPath $taskPartialFile).Hash
[IO.File]::Delete($taskMissingFile)
[IO.File]::WriteAllText($taskBlocker,'fixture')
$taskProcess=Start-Process -FilePath $taskInstaller -ArgumentList ('/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /DIR="'+$taskInstall+'" /LOG="'+$taskRefusalLog+'"') -WindowStyle Hidden -PassThru -Wait
if($taskProcess.ExitCode -ne 7 -or -not (Select-String -LiteralPath $taskRefusalLog -SimpleMatch 'Synthetic active Preview in a separate directory')){
    throw ('Setup did not report the pre-copy conflict (exit '+$taskProcess.ExitCode+')')
}
if((Get-FileHash -LiteralPath $taskPartialFile).Hash -ne $taskPartialHash -or [IO.File]::Exists($taskMissingFile)){
    throw 'Setup modified the application payload despite preflight refusal'
}
Assert-SmokePrivateFiles
[IO.File]::Delete($taskBlocker)
$taskCases=@(@{Options='/TASKS="startnow"';Startup='off';StartNow=1},
    @{Options='/TASKS="autostart"';Startup='on';StartNow=0},
    @{Options='/TASKS=""';Startup='off';StartNow=0},
    @{Options='';Startup='off';StartNow=0})
foreach($taskCase in $taskCases){
    $taskProcess=Start-Process -FilePath $taskInstaller -ArgumentList ('/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /DIR="'+$taskInstall+'" '+$taskCase.Options) -WindowStyle Hidden -PassThru -Wait
    if($taskProcess.ExitCode -ne 0){throw 'Smoke upgrade failed'}
    $taskRegistered=Get-ItemProperty -LiteralPath $taskKey
    if($taskRegistered.SmokeStartup -ne $taskCase.Startup -or $taskRegistered.SmokeStartRequested -ne $taskCase.StartNow){throw 'Independent startup options were ignored or lost on upgrade'}
    Assert-SmokePrivateFiles
}
$taskState=Join-Path $taskInstall 'work/setup-ConfigureStartup.json.state.txt'
foreach($outcome in @('stock','reconnect','ready')){
    [IO.File]::WriteAllText($taskState,$outcome,[Text.Encoding]::ASCII)
    $taskProcess=Start-Process -FilePath $taskInstaller -ArgumentList ('/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /DIR="'+$taskInstall+'" /TASKS="autostart,startnow"') -WindowStyle Hidden -PassThru -Wait
    if($taskProcess.ExitCode -ne 0){throw ('Smoke adapter outcome failed: '+$outcome)}
    $taskRegistered=Get-ItemProperty -LiteralPath $taskKey
    if($taskRegistered.SmokeStartup -ne 'on' -or $taskRegistered.SmokeStartRequested -ne [int]($outcome -eq 'ready')){
        throw ('Start-now did not respect adapter state: '+$outcome)
    }
    Assert-SmokePrivateFiles
}
[IO.File]::Delete($taskState)
foreach($path in @($taskPartialFile,$taskMissingFile)){
    $relative=$path.Substring($taskInstall.Length+1)
    if((Get-FileHash -LiteralPath $path).Hash -ne (Get-FileHash -LiteralPath (Join-Path $taskStage $relative)).Hash){throw 'Retry did not repair the partial payload'}
}
$taskUninstaller=Join-Path $taskInstall 'unins000.exe'
$taskProcess=Start-Process -FilePath $taskUninstaller -ArgumentList '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART' -WindowStyle Hidden -PassThru -Wait
if($taskProcess.ExitCode -ne 0){throw 'Smoke uninstallation failed'}
$taskDeadline=[datetime]::UtcNow.AddSeconds(10)
while((Test-Path -LiteralPath (Join-Path $taskInstall 'outputs/xone-background.exe')) -and [datetime]::UtcNow -lt $taskDeadline){Start-Sleep -Milliseconds 100}
if((Test-Path $taskKey) -or (Test-Path -LiteralPath (Join-Path $taskInstall 'outputs/xone-background.exe'))){throw 'Smoke registration or payload survived removal'}
if((Test-Path -LiteralPath $taskStartShortcut) -or (Test-Path -LiteralPath $taskStopShortcut)){throw 'Smoke start/stop shortcuts survived removal'}
Assert-SmokePrivateFiles
foreach($relative in $taskPrivateFiles){[IO.File]::Delete((Join-Path $taskInstall $relative))}
foreach($relative in @('work/driver-backup','work','config')){[IO.Directory]::Delete((Join-Path $taskInstall $relative))}
[IO.Directory]::Delete($taskInstall)
$taskResult=@{Passed=$true;HardwareHooksExecuted=$false;Version=$taskManifest.Version;PayloadHashesChecked=$taskManifest.Files.Count;InstallPath=$taskInstall;CheckedUtc=[datetime]::UtcNow.ToString('o')}
$taskResult | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $taskOutput 'result.json')
Write-Output 'PASS payload hashes/privacy, blocked upgrade, repair, startup choices, stock/reconnect/ready states, private file preservation and removal. Hardware hooks disabled.'
