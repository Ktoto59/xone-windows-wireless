# SPDX-License-Identifier: GPL-2.0-or-later
[CmdletBinding()]
param([string]$Root,[psobject]$Previous)
$ErrorActionPreference='Stop'
if(-not $PSBoundParameters.ContainsKey('Root')){$Root=Split-Path -Parent $PSScriptRoot}
. (Join-Path $PSScriptRoot 'Setup-Helpers.ps1')

# Copy only diagnostics that are safe to share. Never emit the original IPC document.
$rxCounters=@('NoPendingRuns','SubmissionErrors','CancelDrainErrors')
$delayCounters=@('Count','Over1ms','Over2ms','Over4ms','Over8ms','Over16ms','Over32ms')
$txCounters=@('Packets','Over8ms','Expired','Failed','AudioPackets','ControlPackets','AudioQueueOver1ms',
    'AudioQueueOver4ms','AudioQueueOver8ms','AudioStartGapBuckets')
$radioCounters=@('RxMediaDrops','TxDrainErrors','TxMediaQueueDrops','SessionIterations')
$slotCounters=@('UsbImports','UsbClosed','MailboxDroppedAudio','AudioRxPackets','AudioTxPackets','CaptureDroppedFrames',
    'CaptureConcealedFrames','RenderDroppedFrames','RenderPredictedPackets','RenderRephases','RenderSendGapBuckets',
    'RenderExpiredRequests','RenderExpiredBeforeTx','RenderTxExpired','RenderTxFailed','RenderPcmExpiredFrames',
    'RenderPcmReceivedFrames','RenderPcmEnqueuedFrames','RenderPcmCompletedFrames','RenderPcmDiscardedFrames',
    'RenderPcmCancelledFrames','RenderPcmUncertainFrames','RenderPcmGapFrames','RenderPcmOrderErrors',
    'TimerWakes','TimerLate1ms','TimerLate8ms','StaleAudioEvents','MalformedAudioPackets','AudioResyncs')
$workerFields=@('ThreadId','RequestedMode','RequestedTask','RequestedPriority','Registered','RegistrationError',
    'PrioritySet','PriorityError','ActiveAtStartup','RollbackError','Cpu100ns','Iterations')
$radioDelays=@('CoreToSession','SessionToTxQueue','TxQueueToStart','TxOperation','TxResultToSession')
$slotDelays=@('SessionToCoreMailbox','CoreMailboxToDispatch','RenderSubmitGap','RenderRefillLate')
$txBlockCounters=@('Episodes','TotalUs','Over8ms','Over16ms','Over32ms','Completed','Expired','Cancelled','Failed',
    'Reset','Reimported','Detached','Teardown')
$clockBlockCounters=@('Episodes','OverPeriod','RephasesOnResume')

function Copy-Fields($Source,[string[]]$Names){
    if($null -eq $Source){return $null}
    $result=[ordered]@{}
    foreach($name in $Names){
        $field=$Source.PSObject.Properties[$name]
        if($null -ne $field){$result[$name]=$field.Value}
    }
    [pscustomobject]$result
}
function Copy-Group($Source,[string[]]$Names,[string[]]$Fields){
    if($null -eq $Source){return $null}
    $result=[ordered]@{}
    foreach($name in $Names){
        $field=$Source.PSObject.Properties[$name]
        if($null -ne $field){$result[$name]=Copy-Fields $field.Value $Fields}
    }
    [pscustomobject]$result
}
function Get-AgeMs($ReadTick,$PublishedTick){
    if($null -ne $ReadTick -and $null -ne $PublishedTick -and $ReadTick -ge $PublishedTick){
        [uint64]$ReadTick-[uint64]$PublishedTick
    }
}
function Get-CounterDeltas($Old,$New,[string[]]$Names){
    if($null -eq $Old -or $null -eq $New){return $null}
    $delta=[ordered]@{}
    foreach($name in $Names){
        $a=$Old.PSObject.Properties[$name]
        $b=$New.PSObject.Properties[$name]
        if($null -eq $a -or $null -eq $b -or $null -eq $a.Value -or $null -eq $b.Value){continue}
        if($a.Value -is [array] -and $b.Value -is [array]){
            if($a.Value.Count -ne $b.Value.Count){$delta[$name]=$null;continue}
            $delta[$name]=@(for($i=0;$i -lt $a.Value.Count;$i++){
                if($null -ne $a.Value[$i] -and $null -ne $b.Value[$i] -and $b.Value[$i] -ge $a.Value[$i]){
                    [uint64]$b.Value[$i]-[uint64]$a.Value[$i]
                }else{ $null }
            })
        }else{
            $delta[$name]=if($b.Value -ge $a.Value){[uint64]$b.Value-[uint64]$a.Value}else{$null}
        }
    }
    [pscustomobject]$delta
}
function Compare-Group($Old,$New,[string[]]$Names,[string[]]$Fields){
    if($null -eq $Old -or $null -eq $New){return $null}
    $result=[ordered]@{}
    foreach($name in $Names){
        $delta=Get-CounterDeltas $Old.$name $New.$name $Fields
        if($null -ne $delta){$result[$name]=$delta}
    }
    [pscustomobject]$result
}

$ram=Get-XoneRuntimeState $Root
if(-not $ram.Runtime -or -not (Test-XoneProcess $ram.Runtime.Worker)){throw 'The RAM-status host is not running.'}
$radioId=$ram.Runtime.Radio
$radioLive=$null -ne $radioId -and (Test-XoneProcess $radioId)
$liveRadioId=if($radioLive){$radioId}
$s=if($radioLive){$ram.Radio.AudioScheduling}else{$null}
if($null -ne $s.RadioPid -and $s.RadioPid -ne $radioId.Pid){$s=$null}
$manifest=Read-XoneJson (Join-Path $Root 'release-manifest.json')
$telemetry=$ram.Radio.AudioTelemetryEnabled
if($null -eq $telemetry){$telemetry=$ram.Host.AudioTelemetryEnabled}
if($null -eq $telemetry){$telemetry=$ram.Runtime.AudioTelemetryEnabled}
if($telemetry -eq $false){
    [pscustomobject][ordered]@{
        SchemaVersion=1; CapturedAtUtc=[datetime]::UtcNow.ToString('o')
        RuntimeVersion=if($ram.Runtime.RuntimeVersion){$ram.Runtime.RuntimeVersion}else{$manifest.Version}
        AudioTelemetryEnabled=$false; State='Unavailable'
        Message='Extended audio telemetry is unavailable in this build. Use the Diagnostic build.'
        HostPid=$ram.Runtime.Worker.Pid; RadioPid=$liveRadioId.Pid
        RequestedHeadsetReceiveMode=$ram.Host.RequestedHeadsetReceiveMode
        Profile=Copy-Fields $s.Profile @('Selected','Applied','State')
        Workers=Copy-Group $s.Workers @('Session','Receiver84','Receiver85','MediaTx') $workerFields
    } | ConvertTo-Json -Depth 10
    return
}
$snapshot=[pscustomobject][ordered]@{
    SchemaVersion=1; CapturedAtUtc=[datetime]::UtcNow.ToString('o'); RuntimeVersion=$manifest.Version; AudioTelemetryEnabled=$telemetry
    HostPid=$ram.Runtime.Worker.Pid; RadioPid=$liveRadioId.Pid; RadioStartTicks=$liveRadioId.StartTicks
    RequestedHeadsetReceiveMode=$ram.Host.RequestedHeadsetReceiveMode
    Profile=Copy-Fields $s.Profile @('Selected','Applied','State')
    Radio=Copy-Fields $s ($radioCounters+@('InvalidRxDepth','RxControlHighWater','MaxWriteMutexWaitUs','MaxUserSessionWakeUs',
        'MaxSessionBatchUs','MaxUserRxToSessionUs','SnapshotSequence','PublishedTickMs'))
    Rx=Copy-Group $s.Rx @('0x84','0x85') ($rxCounters+@('Depth','MinPendingObserved','MaxUserRearmUs','MaxUserCompletionToEnqueueUs'))
    Workers=Copy-Group $s.Workers @('Session','Receiver84','Receiver85','MediaTx') $workerFields
    Delays=Copy-Group $s.Delays $radioDelays ($delayCounters+'MaxUs')
    RadioTx=@(if($radioLive -and $null -ne $s){foreach($client in $ram.Radio.Controllers){
        [pscustomobject]@{Wcid=$client.Wcid;SessionGeneration=$client.SessionGeneration;
            UsbTx=Copy-Fields $client.UsbTx ($txCounters+@('MaxUs','LastUs','MaxQueueWaitUs','MaxStartLatenessUs','LastErrorStatus','LastNativeError','LastErrorBytes'))}
    }})
    Slots=@(if($radioLive){for($i=0;$i -lt $ram.Slots.Count;$i++){
        $slot=$ram.Slots[$i]
        if($null -eq $slot.AssociationId -or ($null -ne $slot.RadioPid -and $slot.RadioPid -ne $radioId.Pid)){continue}
        [pscustomobject][ordered]@{
            Slot=$i; Wcid=$slot.Wcid; AssociationId=$slot.AssociationId; Generation=$slot.Generation
            SnapshotAgeMs=Get-AgeMs $ram.ReadTickMs $slot.PublishedTickMs
            AudioWorker=Copy-Fields $slot.AudioWorker $workerFields
            Stats=Copy-Fields $slot ($slotCounters+@('UsbImported','AudioBridge','SnapshotSequence','PublishedTickMs',
                'RadioConnected','RadioAssociated','Ready','RecoveryRequired','AudioLayoutSupported',
                'Mmcss','MmcssRequested','MmcssError','WorkerCpu100ns','WorkerIterations',
                'RenderPcmPendingFrames','RenderPeriodNs','RenderQueueHighWater','RenderPendingHighWater',
                'MaxRadioAudioGapUs','MaxRenderLatenessUs','MaxRenderPcmAgeUs','MaxTimerLatenessUs','MaxMailboxDelayUs',
                'MaxRadioBatchUs','MaxTxCompletionDispatchUs','MaxUsbReplyFlushUs'))
            Delays=Copy-Group $slot.SchedulingDelays $slotDelays ($delayCounters+'MaxUs')
            RenderBlockedByTx=Copy-Fields $slot.RenderBlockedByTx ($txBlockCounters+'MaxUs')
            RenderWaitingForRxClock=Copy-Fields $slot.RenderWaitingForRxClock ($clockBlockCounters+'MaxUs')
        }
    }})
}
$snapshot | Add-Member -NotePropertyName RadioSnapshotAgeMs -NotePropertyValue (Get-AgeMs $ram.ReadTickMs $s.PublishedTickMs)
if($PSBoundParameters.ContainsKey('Previous')){
    if($Previous.SchemaVersion -ne 1){throw 'Previous must be a snapshot from this script parsed by ConvertFrom-Json.'}
    $comparison=[ordered]@{State='Comparable';Radio=$null;Rx=$null;Delays=$null;RadioTx=@();Slots=@()}
    if($Previous.AudioTelemetryEnabled -eq $false){
        $comparison.State='PreviousTelemetryUnavailable'
    }elseif($null -eq $snapshot.RadioPid -or $null -eq $Previous.RadioPid -or
       $null -eq $snapshot.RadioStartTicks -or $null -eq $Previous.RadioStartTicks){
        $comparison.State='MissingRadioIdentity'
    }elseif($snapshot.RadioPid -ne $Previous.RadioPid -or $snapshot.RadioStartTicks -ne $Previous.RadioStartTicks){
        $comparison.State='RadioProcessChanged'
    }else{
        $comparison.Radio=Get-CounterDeltas $Previous.Radio $snapshot.Radio $radioCounters
        $comparison.Rx=Compare-Group $Previous.Rx $snapshot.Rx @('0x84','0x85') $rxCounters
        $comparison.Delays=Compare-Group $Previous.Delays $snapshot.Delays $radioDelays $delayCounters
        $comparison.RadioTx=@(foreach($peer in $snapshot.RadioTx){
            $old=$Previous.RadioTx | Where-Object Wcid -eq $peer.Wcid | Select-Object -First 1
            $state=if($null -eq $old -or $null -eq $old.SessionGeneration -or $null -eq $peer.SessionGeneration){
                'MissingSessionGeneration'
            }elseif($old.SessionGeneration -ne $peer.SessionGeneration){'SessionGenerationChanged'}else{'Comparable'}
            $deltas=if($state -eq 'Comparable'){Get-CounterDeltas $old.UsbTx $peer.UsbTx $txCounters}
            [pscustomobject]@{Wcid=$peer.Wcid;State=$state;Deltas=$deltas}
        })
        $slotIds=@(@($Previous.Slots | ForEach-Object Slot)+@($snapshot.Slots | ForEach-Object Slot) | Sort-Object -Unique)
        $comparison.Slots=@(foreach($id in $slotIds){
            $old=$Previous.Slots | Where-Object Slot -eq $id | Select-Object -First 1
            $current=$snapshot.Slots | Where-Object Slot -eq $id | Select-Object -First 1
            $state=if($null -eq $old -or $null -eq $current -or $null -eq $old.Generation -or $null -eq $current.Generation){
                'MissingSlotIdentity'
            }elseif($old.AssociationId -ne $current.AssociationId){'AssociationChanged'}
            elseif($old.Generation -ne $current.Generation){'GenerationChanged'}else{'Comparable'}
            $deltas=if($state -eq 'Comparable'){
                [pscustomobject]@{
                    Stats=Get-CounterDeltas $old.Stats $current.Stats ($slotCounters+@('WorkerCpu100ns','WorkerIterations'))
                    Delays=Compare-Group $old.Delays $current.Delays $slotDelays $delayCounters
                    RenderBlockedByTx=Get-CounterDeltas $old.RenderBlockedByTx $current.RenderBlockedByTx $txBlockCounters
                    RenderWaitingForRxClock=Get-CounterDeltas $old.RenderWaitingForRxClock $current.RenderWaitingForRxClock $clockBlockCounters
                }
            }
            [pscustomobject]@{Slot=$id;State=$state;Deltas=$deltas}
        })
    }
    $snapshot | Add-Member -NotePropertyName Comparison -NotePropertyValue ([pscustomobject]$comparison)
}
$snapshot | ConvertTo-Json -Depth 10
