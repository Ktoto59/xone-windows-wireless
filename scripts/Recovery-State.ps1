# SPDX-License-Identifier: GPL-2.0-or-later
# Recovery metadata only. No PnP, binder, installer or runtime operations.
function Assert-XoneBindingAdministrator {
    $principal=[Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    if(-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)){throw 'Bind/Restore require an administrator PowerShell session. Plan does not.'}
}
function Assert-XoneRecoveryTree([string]$Path,[switch]$Children){
    # Check ancestors too: a non-linked leaf may still live below a junction.
    $item=Get-Item -LiteralPath $Path -Force -ErrorAction Stop
    while($item){
        if($item.LinkType -in @('SymbolicLink','Junction')){throw 'Linked recovery paths are refused.'}
        if($item -is [IO.FileInfo]){$item=$item.Directory}else{$item=$item.Parent}
    }
    if($Children){foreach($entry in Get-ChildItem -LiteralPath $Path -Recurse -Force -ErrorAction Stop){
        if($entry.LinkType -in @('SymbolicLink','Junction')){throw 'Links inside recovery data are refused.'}
    }}
}
function Assert-XoneRecoveryCatalogSignature([string]$Catalog){
    $signature=Get-AuthenticodeSignature -LiteralPath $Catalog
    if($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'CN=Microsoft Windows Hardware Compatibility Publisher,'){
        throw 'Original Microsoft recovery catalog signature is not verified.'
    }
}
function Test-XoneRecoveryCatalogMember([string]$Catalog,[string]$Member){
    if(-not ('XoneRecoveryCatalogV1' -as [type])){Add-Type -Path (Join-Path $PSScriptRoot 'Recovery-Catalog.cs')}
    return [XoneRecoveryCatalogV1]::Verify($Catalog,$Member)
}
function Get-XoneDriverStoreInf([string]$PublishedInf){
    if(-not ('XoneRecoveryCatalogV1' -as [type])){Add-Type -Path (Join-Path $PSScriptRoot 'Recovery-Catalog.cs')}
    return [XoneRecoveryCatalogV1]::DriverStoreInf($PublishedInf)
}
function Assert-XonePublishedRecoveryPackage([string]$Root,$Saved,[string]$PublishedInf){
    $storeInf=Get-XoneDriverStoreInf $PublishedInf
    $directory=Split-Path -Parent $storeInf
    Assert-XoneRecoveryTree $directory -Children
    if([IO.Path]::GetFileName($storeInf) -ne (Get-XoneAdapterPackage $Saved.InstanceId).Inf){throw 'Unexpected driver store INF.'}
    $storeFiles=@(Get-ChildItem -LiteralPath $directory -Recurse -File -Force -ErrorAction Stop)
    foreach($file in Get-ChildItem -LiteralPath (Get-XoneRecoveryBackupRoot $Root $Saved) -Recurse -File -Force -ErrorAction Stop){
        $matches=@($storeFiles | Where-Object {$_.Name -eq $file.Name})
        if($matches.Count -ne 1 -or (Get-FileHash -LiteralPath $matches[0].FullName -Algorithm SHA256).Hash -ne
           (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash){throw 'Published driver store payload differs from the original recovery package.'}
    }
}
function Get-XoneRecoveryPayloadNames([string]$Inf,$Package){
    $text=[IO.File]::ReadAllText($Inf)
    if(-not $text.Contains(('USB\VID_045E&PID_'+$Package.Model))){throw 'Original INF does not identify the expected adapter model.'}
    $names=@{};$names[$Package.Inf]=$true;$names[$Package.Catalog]=$true
    $section='';$catalogFound=$false;$sourceFound=$false
    foreach($line in ($text -split '\r?\n')){
        $line=($line -replace ';.*$','').Trim()
        if($line -match '^\[([^]]+)\]$'){$section=$Matches[1];continue}
        if($section -eq 'Version' -and $line -match '^CatalogFile(?:\.[^=]+)?\s*=\s*([^\s]+)$'){
            if($Matches[1] -ne $Package.Catalog){throw 'Original INF names an unexpected catalog.'}
            $catalogFound=$true
        }
        if($section -match '^SourceDisksFiles(?:\..*)?$' -and $line){
            if($line -notmatch '^([a-zA-Z0-9_.-]+)\s*='){throw 'Unsupported original INF payload declaration.'}
            $names[$Matches[1]]=$true;$sourceFound=$true
        }
    }
    if(-not $catalogFound -or -not $sourceFound -or -not @($names.Keys | Where-Object {$_ -like '*.sys'}).Count){throw 'Original INF package inventory is incomplete.'}
    return $names
}
function Get-XoneRecoveryInventory([string]$Root,$Saved){
    $backup=Get-XoneRecoveryBackupRoot $Root $Saved
    $rows=@(foreach($file in Get-ChildItem -LiteralPath $backup -Recurse -File -Force -ErrorAction Stop | Sort-Object FullName){
        $file.FullName+'='+(Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256 -ErrorAction Stop).Hash
    })
    return ($rows -join "`n")
}
function Assert-XoneRecoveryPackage([string]$Root,$Saved){
    if(-not (Test-XoneStockBinding $Saved)){throw 'Invalid stock recovery identity.'}
    foreach($name in @('UpperFilters','InterfaceGuids')){
        if($Saved.$name.Present -isnot [bool] -or -not $Saved.$name.PSObject.Properties['Value']){throw 'Original recovery registry snapshots are incomplete.'}
    }
    $backup=Get-XoneRecoveryBackupRoot $Root $Saved
    Assert-XoneRecoveryTree $backup -Children
    $inventory=Get-XoneRecoveryInventory $Root $Saved
    $package=Get-XoneAdapterPackage $Saved.InstanceId
    $files=@(Get-ChildItem -LiteralPath $backup -Recurse -File -Force -ErrorAction Stop)
    $seen=@{}
    foreach($file in $files){
        if($seen.ContainsKey($file.Name)){throw 'Duplicate files in original recovery package.'}
        $seen[$file.Name]=$file.FullName
    }
    if(-not $seen.ContainsKey($package.Inf) -or -not $seen.ContainsKey($package.Catalog)){throw 'Original recovery INF or catalog is missing.'}
    $hash=(Get-FileHash -LiteralPath $seen[$package.Inf] -Algorithm SHA256).Hash.ToLowerInvariant()
    if($Saved.BackupInfSHA256 -and $Saved.BackupInfSHA256 -ne $hash){throw 'Saved INF hash differs from the original recovery package.'}
    $expected=Get-XoneRecoveryPayloadNames $seen[$package.Inf] $package
    if($seen.Count -ne $expected.Count){throw 'Original recovery package has missing or unexpected files.'}
    $catalog=$seen[$package.Catalog]
    Assert-XoneRecoveryCatalogSignature $catalog
    foreach($name in $expected.Keys){
        if(-not $seen.ContainsKey($name)){throw 'Original recovery package is incomplete.'}
        if($name -ne $package.Catalog -and -not (Test-XoneRecoveryCatalogMember $catalog $seen[$name])){
            throw ('Original recovery catalog membership verification failed: '+$name)
        }
    }
    if((Get-XoneRecoveryInventory $Root $Saved) -cne $inventory){throw 'Original recovery package changed during verification.'}
    return $hash
}
function Get-XoneRecoveryDevice([string]$InstanceId){
    $device=Get-PnpDevice -InstanceId $InstanceId -PresentOnly -ErrorAction Stop
    if(-not $device -or $device.InstanceId -ne $InstanceId -or $device.Status -ne 'OK'){throw 'The exact saved adapter is not present and ready.'}
    $values=@{}
    foreach($key in @('Service','DriverInfPath','DriverInfSection')){
        $values[$key]=[string](Get-PnpDeviceProperty -InstanceId $InstanceId -KeyName ('DEVPKEY_Device_'+$key) -ErrorAction Stop).Data
    }
    return [pscustomobject]@{InstanceId=$device.InstanceId;Service=$values.Service;InfName=$values.DriverInfPath;Section=$values.DriverInfSection}
}
function Assert-XoneRecoveryDevice($Device,$Saved,[string]$Hash){
    if($Device.InstanceId -ne $Saved.InstanceId){throw 'Recovery belongs to a different adapter.'}
    $section=$Device.Section -replace '(?i)\.NT(?:amd64|x86|arm64)?(?:\..*)?$',''
    if($Device.Service -eq $Saved.Service){
        if($section -ne $Saved.Section -or $Device.InfName -notmatch '^oem\d+\.inf$'){throw 'The current stock driver section or INF is unconfirmed.'}
        $active=$Saved | ConvertTo-Json -Depth 20 | ConvertFrom-Json
        $active.InfName=$Device.InfName
        $inf=Get-XoneRecoveryInf $active
        if(-not [IO.File]::Exists($inf) -or (Get-FileHash -LiteralPath $inf -Algorithm SHA256).Hash -ne $Hash){throw 'Current stock INF differs from the original recovery package.'}
    }elseif($Device.Service -eq 'WinUSB'){
        if($Device.InfName -ne 'winusb.inf' -or $section -ne 'WINUSB'){throw 'The active WinUSB binding is unconfirmed.'}
    }else{throw 'Unexpected adapter driver; recovery reconciliation refused.'}
}
function Read-XoneRecoveryBytes([string]$Path){
    # Unlike the general UI reader, an IO error must never mean "no state".
    return [IO.File]::ReadAllBytes($Path)
}
function Complete-XoneRecoveryReplace([string]$Temporary,[string]$Path,[string]$Archive){
    # Replace and archive the previous state in one filesystem operation. There
    # is no interval in which binding-state.json is absent; no fallback to Move.
    [IO.File]::Replace($Temporary,$Path,$Archive)
}
function Write-XoneRecoveryState([string]$Root,[byte[]]$Expected,$Value){
    $path=Join-Path $Root 'work/binding-state.json'
    $temporary=$path+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
    $archive=Join-Path $Root ('work/binding-state-'+[datetime]::UtcNow.ToString('yyyyMMdd-HHmmss-fffffff')+'-'+[guid]::NewGuid().ToString('N')+'.json')
    try{
        $bytes=[Text.UTF8Encoding]::new($false).GetBytes(($Value | ConvertTo-Json -Depth 100))
        $stream=[IO.FileStream]::new($temporary,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
        try{$stream.Write($bytes,0,$bytes.Length);$stream.Flush($true)}finally{$stream.Dispose()}
        if([Convert]::ToBase64String((Read-XoneRecoveryBytes $path)) -cne [Convert]::ToBase64String($Expected)){throw 'Recovery state changed concurrently; retry without replacing it.'}
        Complete-XoneRecoveryReplace $temporary $path $archive
    }finally{if([IO.File]::Exists($temporary)){[IO.File]::Delete($temporary)}}
}
function Sync-XoneRecoveryState([string]$Root,[string]$InstanceId,[switch]$Update,[IO.FileStream]$Lease,[switch]$ReadOnly){
    if($ReadOnly -and ($Update -or $Lease)){throw 'Read-only recovery validation cannot update or hold a lease.'}
    $path=Join-Path $Root 'work/binding-state.json'
    Assert-XoneRecoveryTree $path
    $ownedLease=$null
    if(-not $Lease -and -not $ReadOnly){$ownedLease=[IO.FileStream]::new(($path+'.lock'),[IO.FileMode]::OpenOrCreate,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)}
    try{
        $original=Read-XoneRecoveryBytes $path
        $saved=[Text.Encoding]::UTF8.GetString($original).TrimStart([char]0xfeff) | ConvertFrom-Json
        if($saved.InstanceId -ne $InstanceId){throw 'Recovery belongs to a different adapter.'}
        $hash=Assert-XoneRecoveryPackage $Root $saved
        $inventory=Get-XoneRecoveryInventory $Root $saved
        $device=Get-XoneRecoveryDevice $InstanceId
        Assert-XoneRecoveryDevice $device $saved $hash
        if($device.Service -eq $saved.Service){
            $active=[pscustomobject]@{InfName=$device.InfName}
            Assert-XonePublishedRecoveryPackage $Root $saved (Get-XoneRecoveryInf $active)
        }
        if($ReadOnly -and [Convert]::ToBase64String((Read-XoneRecoveryBytes $path)) -cne [Convert]::ToBase64String($original)){
            throw 'Recovery state changed during preflight. Retry Setup.'
        }
        if($device.Service -eq $saved.Service -and $device.InfName -ne $saved.InfName){
            if(-not $saved.BackupInfSHA256){throw 'OEM renumbering requires the originally recorded INF SHA-256.'}
            $next=$saved | ConvertTo-Json -Depth 100 | ConvertFrom-Json
            $next.InfName=$device.InfName
            if($Update){
                # Recheck all evidence immediately before the metadata commit.
                if((Assert-XoneRecoveryPackage $Root $saved) -ne $hash){throw 'Recovery package changed during reconciliation.'}
                if((Get-XoneRecoveryInventory $Root $saved) -cne $inventory){throw 'Recovery package changed during reconciliation.'}
                $confirmed=Get-XoneRecoveryDevice $InstanceId
                Assert-XoneRecoveryDevice $confirmed $saved $hash
                Assert-XonePublishedRecoveryPackage $Root $saved (Get-XoneRecoveryInf ([pscustomobject]@{InfName=$confirmed.InfName}))
                if(($confirmed | ConvertTo-Json -Compress) -cne ($device | ConvertTo-Json -Compress)){throw 'Adapter binding changed during reconciliation.'}
                Write-XoneRecoveryState $Root $original $next
            }
            return $next
        }
        return $saved
    }finally{if($ownedLease){$ownedLease.Dispose()}}
}
