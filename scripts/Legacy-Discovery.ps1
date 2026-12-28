# SPDX-License-Identifier: GPL-2.0-or-later
# Development only. The installed host discovers devices automatically.
function Add-XoneApplicationDevice([string]$Root,[string]$InstanceId,[ValidateSet('controller-0b12-usb.json','headset-0b17-usb.json','headset-0b32-usb.json')][string]$Profile){
    $path=Join-Path $Root 'config/devices.local.json'
    $config=Read-XoneDeviceConfig $path -AllowEmpty
    $InstanceId=Resolve-XoneAdapterInstance $InstanceId
    if($config.AdapterInstanceId -and $config.AdapterInstanceId -ne $InstanceId){throw 'Select the adapter saved by this application.'}
    Stop-XoneManagedBridge $Root;Assert-XoneRadioIdle
    if(-not (Test-XoneFirmware $Root)){throw 'Complete adapter setup first.'}
    if((Get-PnpDeviceProperty -InstanceId $InstanceId -KeyName DEVPKEY_Device_Service).Data -ne 'WinUSB'){throw 'Complete adapter setup first.'}
    $stamp=[guid]::NewGuid().ToString('N');$stop=Join-Path $Root ('work/enroll-'+$stamp+'.stop');$log=Join-Path $Root ('work/enroll-'+$stamp+'.log');$errorLog=Join-Path $Root ('work/enroll-'+$stamp+'.err')
    $arguments='controller-test --instance '+(Quote-XonePath $InstanceId)+' --firmware '+(Quote-XonePath (Join-Path $Root 'work/firmware/FW_ACC_00U.bin'))+' --seconds 90 --stop-file '+(Quote-XonePath $stop)
    $process=Start-Process -FilePath (Join-Path $Root 'outputs/xone-probe.exe') -ArgumentList $arguments -WorkingDirectory $Root -WindowStyle Hidden -RedirectStandardOutput $log -RedirectStandardError $errorLog -PassThru
    $found=$null;$stream=$null;$reader=$null
    try{
        $deadline=[datetime]::UtcNow.AddSeconds(90);$observed=@{};$pendingText=''
        while(-not $process.HasExited -and [datetime]::UtcNow -lt $deadline){
            if(-not $reader -and [IO.File]::Exists($log)){$stream=[IO.FileStream]::new($log,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete));$reader=[IO.StreamReader]::new($stream)}
            if($reader){
                $pendingText+=$reader.ReadToEnd()
                $lastNewline=$pendingText.LastIndexOf("`n")
                $completeText=if($lastNewline -ge 0){$pendingText.Substring(0,$lastNewline+1)}else{''}
                $pendingText=if($lastNewline -ge 0){$pendingText.Substring($lastNewline+1)}else{$pendingText}
                if($pendingText.Length -gt 131072){throw 'Malformed enrollment output. Restart the adapter and try again.'}
                foreach($line in ($completeText -split "`n")){
                    foreach($mac in @(Get-XoneDiscoveredMacs $line)){if($mac -notin @($config.Devices.Mac)){$observed[$mac]=$true}}
                }
            }
            if($observed.Count -gt 1){throw 'More than one new device was found. Turn off the other Xbox devices and try again.'}
            if($observed.Count -eq 1){$found=@($observed.Keys)[0];break}
            Start-Sleep -Milliseconds 250;$process.Refresh()
        }
        if(-not $found){throw 'No new device connected. Turn on pairing on the selected device and press the adapter pairing button, then try again.'}
    }finally{
        if($reader){$reader.Dispose()}elseif($stream){$stream.Dispose()}
        [IO.File]::WriteAllText($stop,'stop')
        if(-not $process.WaitForExit(10000)){$process.Kill();$process.WaitForExit();throw 'The enrollment radio session did not stop cleanly. Reconnect the adapter before retrying.'}
    }
    if($process.ExitCode -ne 0){throw 'The radio session failed. Reconnect the adapter and retry; your saved devices were preserved.'}
    $name=switch($Profile){'controller-0b12-usb.json'{'controller'};'headset-0b17-usb.json'{'older-headset'};'headset-0b32-usb.json'{'newer-headset'}}
    $original=Read-XoneJson $path
    $entries=@($original.Devices | Where-Object {$_.Profile -ne $Profile})+@([pscustomobject]@{Name=$name;Mac=$found;Profile=$Profile})
    Set-XoneSetupConfig $Root $InstanceId $entries
}

function Invoke-XoneLegacyDiscovery([string]$taskRoot,[string]$InstanceId,[string]$DiscoveryPath){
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
