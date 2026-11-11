# SPDX-License-Identifier: GPL-2.0-or-later
param([Parameter(Mandatory=$true)][string]$PackageDirectory,[string]$SignedVariantDirectory='')
$ErrorActionPreference='Stop'
$sourceRoot=Split-Path -Parent $PSScriptRoot
. (Join-Path $sourceRoot 'scripts/Setup-Helpers.ps1')
. (Join-Path $sourceRoot 'scripts/Mode-Helpers.ps1')
$fixture=Join-Path $sourceRoot ('work/renumber-test-'+[guid]::NewGuid().ToString('N')+' spaced')
$adapterId='USB\VID_045E&PID_02FE\TEST'
$global:recoveryMock=@{InstanceId=$adapterId;Status='OK';Service='mt7612US';InfName='oem4.inf';Section='MTWLAN.ndi.NTamd64';Calls=[Collections.Generic.List[string]]::new();FailBind=$true}
$global:recoveryPublished=Join-Path $fixture 'published'
$checks=0
function Check($Value,[string]$Message){if(-not $Value){throw $Message};$script:checks++}
function Reject([scriptblock]$Operation,[string]$Message){$failed=$false;try{& $Operation | Out-Null}catch{$failed=$true;$script:lastRejected=$_.Exception.Message};Check $failed $Message}
function Get-PnpDevice {param($InstanceId,[switch]$PresentOnly,$ErrorAction)
    return [pscustomobject]@{InstanceId=$recoveryMock.InstanceId;Status=$recoveryMock.Status}
}
function Get-PnpDeviceProperty {param($InstanceId,$KeyName,$ErrorAction)
    $data=switch($KeyName){
        DEVPKEY_Device_Service {$recoveryMock.Service}
        DEVPKEY_Device_DriverInfPath {$recoveryMock.InfName}
        DEVPKEY_Device_DriverInfSection {$recoveryMock.Section}
        default {throw 'Unexpected PnP property in isolated test'}
    }
    return @{Data=$data}
}
function Get-XoneRecoveryInf($State){return (Join-Path $global:recoveryPublished $State.InfName)}
function Get-XoneDriverStoreInf($PublishedInf){return (Join-Path $global:recoveryStore 'mt7612us_RL.inf')}
function Get-XoneDeviceService($InstanceId){return $recoveryMock.Service}
function Invoke-XonePnputil {throw 'Test attempted a real PnP operation'}
function Stop-XoneBridge {}
try{
    foreach($dir in @('drivers/stock','published','scripts','outputs')){[void][IO.Directory]::CreateDirectory((Join-Path $fixture $dir))}
    Copy-Item -LiteralPath (Join-Path $PackageDirectory '02FE.cab') -Destination (Join-Path $fixture 'drivers/stock/02FE.cab')
    $prepared=Get-XonePreparedStockPackage $fixture $adapterId
    $hash=(Get-FileHash -LiteralPath $prepared.Inf -Algorithm SHA256).Hash.ToLowerInvariant()
    $saved=[pscustomobject]@{InstanceId=$adapterId;Service='mt7612US';InfName='oem2.inf';Section='MTWLAN.ndi';BackupInfSHA256=$hash;DriverVersion='retained-original';
        UpperFilters=[pscustomobject]@{Present=$true;Value=@('xboxgip','retained-filter')};InterfaceGuids=[pscustomobject]@{Present=$false;Value=@()};
        IdlePower=[pscustomobject]@{SelectiveSuspendEnabled=[pscustomobject]@{Present=$true;Value=0;Kind='DWord'}};Unknown=[pscustomobject]@{Keep=@(1,2,3)}}
    $branch=$saved.Unknown
    foreach($n in 1..15){$branch | Add-Member -NotePropertyName Next -NotePropertyValue ([pscustomobject]@{Retain=$n});$branch=$branch.Next}
    $backup=Get-XoneRecoveryBackupRoot $fixture $saved
    $packageFolder=Join-Path $backup 'original-package'
    [void][IO.Directory]::CreateDirectory($packageFolder)
    $global:recoveryStore=$packageFolder
    Get-ChildItem -LiteralPath $prepared.Directory -File | Copy-Item -Destination $packageFolder
    if($SignedVariantDirectory){
        $variantSys=@(Get-ChildItem -LiteralPath $SignedVariantDirectory -Recurse -File -Filter 'mt7612us.sys')
        Check ($variantSys.Count -eq 1) 'Variant fixture is ambiguous'
        Check (-not (Test-XoneRecoveryCatalogMember (Join-Path $prepared.Directory 'mt7612us.cat') $variantSys[0].FullName)) 'Unrelated independently signed SYS was accepted by the wrong catalog'
        foreach($file in Get-ChildItem -LiteralPath $prepared.Directory -File){
            $matches=@(Get-ChildItem -LiteralPath $SignedVariantDirectory -Recurse -File -Filter $file.Name)
            Check ($matches.Count -eq 1) 'Variant fixture payload is ambiguous'
            Copy-Item -LiteralPath $matches[0].FullName -Destination (Join-Path $packageFolder $file.Name) -Force
        }
    }
    Copy-Item -LiteralPath $prepared.Inf -Destination (Join-Path $global:recoveryPublished 'oem4.inf')
    [IO.File]::WriteAllText((Join-Path $global:recoveryPublished 'oem2.inf'),'OEM number now belongs to an unrelated driver')
    Write-XoneJson (Join-Path $fixture 'config/devices.local.json') @{Version=1;AutoDetect=$true;BridgeBackend='cpp';AdapterInstanceId=$adapterId;Devices=@();UserOption='keep'}
    $path=Join-Path $fixture 'work/binding-state.json'
    Write-XoneJson $path $saved -Depth 100
    $original=[IO.File]::ReadAllBytes($path)
    $backupHashes=@{};foreach($f in Get-ChildItem $packageFolder -File){$backupHashes[$f.Name]=(Get-FileHash $f.FullName).Hash}
    $plan=Sync-XoneRecoveryState $fixture $adapterId
    Check ($plan.InfName -eq 'oem4.inf' -and (Read-XoneJson $path).InfName -eq 'oem2.inf') 'Check mode wrote metadata or failed to prove renumbering'
    Check (@(Get-ChildItem (Join-Path $fixture 'work') -Filter 'binding-state-*.json').Count -eq 0) 'Check mode created an archive'
    if($SignedVariantDirectory){
        $global:recoveryStore=$prepared.Directory
        Reject {Assert-XoneRecovery $fixture $adapterId} 'Same INF with different signed DriverStore payload was accepted'
        $global:recoveryStore=$packageFolder
    }
    $actual=Assert-XoneRecovery $fixture $adapterId
    Check ($actual.InfName -eq 'oem4.inf') 'OEM renumbering was not reconciled'
    $archives=@(Get-ChildItem (Join-Path $fixture 'work') -Filter 'binding-state-*.json')
    Check ($archives.Count -eq 1 -and [Convert]::ToBase64String([IO.File]::ReadAllBytes($archives[0].FullName)) -ceq [Convert]::ToBase64String($original)) 'Archive did not preserve exact original state bytes'
    $expected=$saved | ConvertTo-Json -Depth 100 | ConvertFrom-Json;$expected.InfName='oem4.inf'
    Check (($actual | ConvertTo-Json -Depth 100 -Compress) -ceq ($expected | ConvertTo-Json -Depth 100 -Compress)) 'Reconciliation changed original settings or unknown fields'
    [void](Assert-XoneRecovery $fixture $adapterId)
    Check (@(Get-ChildItem (Join-Path $fixture 'work') -Filter 'binding-state-*.json').Count -eq 1) 'Repeated reconciliation is not idempotent'
    foreach($f in Get-ChildItem $packageFolder -File){Check ((Get-FileHash $f.FullName).Hash -eq $backupHashes[$f.Name]) 'Original backup changed'}

    # Current and saved hashes, identity, service and section all fail closed.
    Write-XoneJson $path $saved -Depth 100
    foreach($field in @('InstanceId','Status','Service','Section')){
        $value=$recoveryMock[$field];$recoveryMock[$field]='UNCONFIRMED'
        Reject {Assert-XoneRecovery $fixture $adapterId} ('Unconfirmed device accepted: '+$field)
        Check ((Read-XoneJson $path).InfName -eq 'oem2.inf') 'Rejected proof rewrote metadata'
        $recoveryMock[$field]=$value
    }
    Reject {Assert-XoneRecovery $fixture 'USB\VID_045E&PID_02FE\OTHER'} 'Another requested adapter accepted'
    $bad=$saved | ConvertTo-Json -Depth 100 | ConvertFrom-Json;$bad.BackupInfSHA256='a'*64
    Write-XoneJson $path $bad -Depth 100
    Reject {Assert-XoneRecovery $fixture $adapterId} 'Mismatched saved hash accepted'
    Write-XoneJson $path $saved -Depth 100
    $published=Join-Path $global:recoveryPublished 'oem4.inf';[IO.File]::WriteAllText($published,'wrong current INF')
    Reject {Assert-XoneRecovery $fixture $adapterId} 'Mismatched active INF hash accepted'
    Copy-Item -LiteralPath $prepared.Inf -Destination $published -Force
    foreach($file in @(Get-ChildItem $packageFolder -File)){
        $bytes=[IO.File]::ReadAllBytes($file.FullName);[IO.File]::WriteAllText($file.FullName,'damaged')
        Reject {Assert-XoneRecovery $fixture $adapterId} ('Damaged payload accepted: '+$file.Name)
        Reject {Resolve-XoneRestoreDriver $fixture $saved} 'Damaged backup was bypassed by fallback'
        [IO.File]::WriteAllBytes($file.FullName,$bytes)
    }
    $missing=Join-Path $packageFolder 'mt7612us.sys';$bytes=[IO.File]::ReadAllBytes($missing);[IO.File]::Delete($missing)
    Reject {Assert-XoneRecovery $fixture $adapterId} 'Missing binary accepted';[IO.File]::WriteAllBytes($missing,$bytes)
    $extra=Join-Path $packageFolder 'extra.sys';[IO.File]::WriteAllText($extra,'unexpected')
    Reject {Assert-XoneRecovery $fixture $adapterId} 'Extra payload accepted';[IO.File]::Delete($extra)
    $legacy=$saved | ConvertTo-Json -Depth 100 | ConvertFrom-Json;$legacy.PSObject.Properties.Remove('BackupInfSHA256')
    Write-XoneJson $path $legacy -Depth 100
    Reject {Assert-XoneRecovery $fixture $adapterId} 'Legacy state without recorded hash was renumbered'
    Write-XoneJson $path $saved -Depth 100

    $deviceReader=${function:Get-XoneRecoveryDevice}
    $script:reads=0
    function Get-XoneRecoveryDevice($InstanceId){
        $script:reads++
        $inf=if($script:reads -eq 1){'oem4.inf'}else{'oem8.inf'}
        return [pscustomobject]@{InstanceId=$InstanceId;Service='mt7612US';InfName=$inf;Section='MTWLAN.ndi'}
    }
    Copy-Item -LiteralPath $prepared.Inf -Destination (Join-Path $global:recoveryPublished 'oem8.inf')
    Reject {Assert-XoneRecovery $fixture $adapterId} 'Binding change during proof was accepted'
    Check ((Read-XoneJson $path).InfName -eq 'oem2.inf') 'Changing binding committed a stale proof'
    Set-Item Function:Get-XoneRecoveryDevice $deviceReader

    # Real Windows sharing denial: Replace cannot delete/replace the open state.
    $deny=[IO.FileStream]::new($path,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::Read)
    try{Reject {Assert-XoneRecovery $fixture $adapterId} 'Failed atomic replacement returned success'}finally{$deny.Dispose()}
    Check ((Read-XoneJson $path).InfName -eq 'oem2.inf') 'Write failure lost original state'
    Check (@(Get-ChildItem (Join-Path $fixture 'work') -Filter '*.tmp').Count -eq 0) 'Write failure left temporary JSON'
    $lease=[IO.FileStream]::new(($path+'.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    try{Reject {Assert-XoneRecovery $fixture $adapterId} 'Concurrent recovery writer was accepted'}finally{$lease.Dispose()}
    $replace=${function:Complete-XoneRecoveryReplace}
    function Complete-XoneRecoveryReplace {throw 'Injected archive/write failure'}
    Reject {Assert-XoneRecovery $fixture $adapterId} 'Injected archive failure returned success'
    Check ((Read-XoneJson $path).InfName -eq 'oem2.inf') 'Archive failure changed state'
    Set-Item Function:Complete-XoneRecoveryReplace $replace
    $concurrent=$saved | ConvertTo-Json -Depth 100 | ConvertFrom-Json;$concurrent.DriverVersion='concurrent edit'
    $before=Read-XoneRecoveryBytes $path;Write-XoneJson $path $concurrent -Depth 100
    Reject {Write-XoneRecoveryState $fixture $before $expected} 'Concurrent state edit was overwritten'
    Check ((Read-XoneJson $path).DriverVersion -eq 'concurrent edit') 'Concurrent user data was lost'
    Write-XoneJson $path $saved -Depth 100

    # Real Switch-WinUSB control flow, with EVERY hardware/registry operation
    # replaced by fail-closed fixtures. The empty .exe is never executed.
    foreach($name in @('Switch-WinUSB.ps1','Device-Config.ps1','Adapter-IdlePower.ps1')){
        Copy-Item -LiteralPath (Join-Path $sourceRoot ('scripts/'+$name)) -Destination (Join-Path $fixture 'scripts')
    }
    $mockPath=Join-Path $fixture 'scripts/Setup-Helpers.ps1'
    $sourceHelper=(Join-Path $sourceRoot 'scripts/Setup-Helpers.ps1').Replace("'","''")
    [IO.File]::WriteAllText($mockPath,". '$sourceHelper'`n"+@'
function Assert-XoneBindingAdministrator {}
function Get-XoneDriverStoreInf($PublishedInf){return (Join-Path $global:recoveryStore 'mt7612us_RL.inf')}
function Get-XoneRecoveryInf($State){Join-Path $global:recoveryPublished $State.InfName}
function Invoke-XoneBindingHelper($Binder,$Action,$InstanceId,$Inf,$Section){
    $global:recoveryMock.Calls.Add($Action+':'+[IO.Path]::GetFileName($Inf)+':'+$Section)
    if($Action -eq 'plan' -and $global:recoveryMock.PlanChanges){$global:recoveryMock.Service='Unexpected'}
    if($Action -eq 'install' -and $Inf.EndsWith('winusb.inf')){if($global:recoveryMock.FailBind){return 7};$global:recoveryMock.Service='WinUSB';$global:recoveryMock.InfName='winusb.inf';$global:recoveryMock.Section='WINUSB.NT'}
    elseif($Action -eq 'install'){$global:recoveryMock.Service='mt7612US';$global:recoveryMock.InfName=[IO.Path]::GetFileName($Inf);$global:recoveryMock.Section='MTWLAN.ndi'}
    return 0
}
function Invoke-XonePnputil {throw 'Unexpected PnP operation in fixture'}
function Enable-XoneIdlePower($Path){$global:recoveryMock.Calls.Add('Power:Enable')}
function Restore-XoneIdlePower($Path,$Saved){$global:recoveryMock.Calls.Add('Power:Restore')}
function New-ItemProperty {param($LiteralPath,$Name,$Value,$PropertyType,[switch]$Force) $global:recoveryMock.Calls.Add('Registry:'+ $Name)}
function Remove-ItemProperty {param($LiteralPath,$Name) $global:recoveryMock.Calls.Add('RegistryRemove:'+ $Name)}
function New-Item {param($Path,[switch]$Force) if($Path -notlike 'HKLM:*'){throw 'Unexpected fixture directory creation'}}
'@,[Text.UTF8Encoding]::new($true))
    [IO.File]::WriteAllText((Join-Path $fixture 'outputs/xone-bind.exe'),'must never execute')
    # Exercise source helpers against a separate installed root.
    Copy-Item -LiteralPath (Join-Path $fixture 'scripts') -Destination (Join-Path $fixture 'maintenance') -Recurse
    $switch=Join-Path $fixture 'maintenance/Switch-WinUSB.ps1'
    Reject {& $switch -Root $fixture -Mode Bind -InstanceId $adapterId} 'Injected WinUSB failure returned success'
    Check ($recoveryMock.Calls.Contains('install:oem4.inf:MTWLAN.ndi') -and $recoveryMock.Calls.Contains('Power:Restore')) ('Failed bind did not rollback: '+$script:lastRejected+'; calls='+($recoveryMock.Calls -join ','))
    Check ((Read-XoneJson $path).InfName -eq 'oem4.inf') 'Rollback restored stale OEM metadata'
    $recoveryMock.FailBind=$false;$recoveryMock.Calls.Clear()
    & $switch -Root $fixture -Mode Bind -InstanceId $adapterId | Out-Null
    Check ($recoveryMock.Service -eq 'WinUSB') 'Retry did not use the reconciled state'
    [void](Assert-XoneRecovery $fixture $adapterId)
    $recoveryMock.Calls.Clear();$recoveryMock.PlanChanges=$true
    Reject {& $switch -Root $fixture -Mode Restore -InstanceId $adapterId} 'Device change during Restore plan was accepted'
    Check (-not $recoveryMock.Calls.Contains('Power:Restore') -and -not $recoveryMock.Calls.Contains('Registry:UpperFilters')) 'Changed Restore plan mutated registry or policy'
    $recoveryMock.PlanChanges=$false;$recoveryMock.Service='WinUSB'
    & $switch -Root $fixture -Mode Restore -InstanceId $adapterId | Out-Null
    Check ($recoveryMock.Service -eq 'mt7612US') 'Restore failed after reconciliation'
    $recoveryMock.Calls.Clear();& $switch -Root $fixture -Mode Restore -InstanceId $adapterId | Out-Null
    Check (@($recoveryMock.Calls | Where-Object {$_ -like 'install:*' -or $_ -like 'plan:*'}).Count -eq 0) 'Repeated Restore rebound the already-stock driver'
    $mode=Get-XoneModeAdapter $fixture
    Check ($mode.Service -eq 'mt7612US') 'Mode shortcut could not validate reconciled stock binding'
    Restore-XoneForRemoval $fixture
    Check ((Read-XoneJson (Join-Path $fixture 'config/devices.local.json')).UserOption -eq 'keep') 'Uninstall guard changed configuration'
    foreach($f in Get-ChildItem $packageFolder -File){Check ((Get-FileHash $f.FullName).Hash -eq $backupHashes[$f.Name]) 'Round trip changed original backup'}
    # Setup follows the same reconciled state before invoking its mocked Bind.
    Write-XoneJson $path $saved -Depth 100
    function Stop-XoneManagedBridge($Root){$recoveryMock.Calls.Add('Setup:StopMock')}
    function Assert-XoneRadioIdle {}
    function Initialize-XonePrerequisites($Root,[switch]$AllowPendingRestart){}
    function Invoke-XonePnputil([string[]]$Arguments){
        if($Arguments[0] -ne '/restart-device'){throw 'Unexpected mock Setup PnP operation'}
        return 0
    }
    $setup=Initialize-XoneApplication $fixture $adapterId
    Check (-not $setup.ReconnectRequired -and $recoveryMock.Service -eq 'WinUSB') 'Setup failed with renumbered recovery metadata'
    Check ((Read-XoneJson $path).InfName -eq 'oem4.inf' -and (Read-XoneJson $path).DriverVersion -eq 'retained-original') 'Setup replaced original recovery data'
    Check ((Read-XoneJson (Join-Path $fixture 'config/devices.local.json')).UserOption -eq 'keep') 'Setup discarded user preferences'
    Write-Output ("PASS $checks recovery renumbering checks; authentic pinned package, atomic archive, strict refusal, retry, mocked Bind rollback/Restore/mode/uninstall; no real PnP/runtime operations")
}finally{
    $resolved=[IO.Path]::GetFullPath($fixture)
    $boundary=[IO.Path]::GetFullPath((Join-Path $sourceRoot 'work'))+[IO.Path]::DirectorySeparatorChar
    if(-not $resolved.StartsWith($boundary,[StringComparison]::OrdinalIgnoreCase)){throw 'Cleanup outside work refused'}
    if([IO.Directory]::Exists($resolved)){Remove-Item -LiteralPath $resolved -Recurse -Force}
    Remove-Variable recoveryMock,recoveryPublished,recoveryStore -Scope Global -ErrorAction SilentlyContinue
}
