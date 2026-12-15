"""Bounded, read-only TDR evidence collected only after the owned workload has stopped."""
import datetime
import json
import os
import subprocess
import sys


def recent_events(incident_utc):
    if sys.platform != 'win32':
        return dict(available=False, reason='Windows event logs unavailable on this platform')
    # Query each log independently: no System matches must not hide Application WER evidence.
    query = r'''
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
$start=[DateTimeOffset]::Parse($env:RADIANCE_GPU_EVENT_INCIDENT_UTC).UtcDateTime.AddSeconds(-60)
$finish=[DateTime]::UtcNow
$system=@(Get-WinEvent -FilterHashtable @{LogName='System';ProviderName='nvlddmkm';Id=13,153;StartTime=$start;EndTime=$finish} -MaxEvents 64 -ErrorAction SilentlyContinue)
$application=@(Get-WinEvent -FilterHashtable @{LogName='Application';ProviderName='Windows Error Reporting';Id=1001;StartTime=$start;EndTime=$finish} -MaxEvents 64 -ErrorAction SilentlyContinue | Where-Object {$_.Message -match 'LiveKernelEvent|LKD_0x141|Tdr:'})
function Summarize($rows) {
 @($rows | ForEach-Object {
  $message=[string]$_.Message
  [ordered]@{timeUtc=$_.TimeCreated.ToUniversalTime().ToString('o');recordId=$_.RecordId;id=$_.Id;provider=$_.ProviderName;message=$message.Substring(0,[Math]::Min(4096,$message.Length))}
 })
}
[ordered]@{available=$true;windowStartUtc=$start.ToString('o');windowEndUtc=$finish.ToString('o');maxEventsPerLog=64;systemEvents=@(Summarize $system);liveKernelEvents=@(Summarize $application)} | ConvertTo-Json -Depth 5 -Compress
'''
    output = subprocess.check_output(
        ['powershell', '-NoProfile', '-NonInteractive', '-Command', query],
        text=True, encoding='utf8', errors='replace', timeout=5,
        creationflags=subprocess.CREATE_NO_WINDOW,
        env=dict(os.environ, RADIANCE_GPU_EVENT_INCIDENT_UTC=incident_utc))
    return json.loads(output)


def capture(case, incident_utc):
    path = case / 'windows-gpu-events.json'
    if path.exists():
        return path
    try:
        evidence = recent_events(incident_utc)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        evidence = dict(available=False, error=str(error))
    evidence.update(incidentUtc=incident_utc,
                    capturedUtc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                    limitation='Read-only bounded event-log excerpt; missing events do not disprove a TDR; no kernel dump is copied')
    with path.open('x', encoding='utf8') as stream:
        json.dump(evidence, stream, ensure_ascii=False, indent=2)
        stream.write('\n')
    return path
