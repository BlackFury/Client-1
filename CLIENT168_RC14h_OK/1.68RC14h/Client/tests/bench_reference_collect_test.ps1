param([Parameter(Mandatory=$true)][string]$Collector)
$ErrorActionPreference='Stop'
$root=Join-Path ([IO.Path]::GetTempPath()) ('t5c-bench-test-'+[Guid]::NewGuid().ToString('N'))
try {
    New-Item -ItemType Directory -Path $root|Out-Null
    $script=Join-Path $root 'T5C-Releve-Bancs.ps1'
    Copy-Item -LiteralPath $Collector -Destination $script
    $id='test-partial'
    $session=Join-Path $root ('T5C-reference-bancs/session-'+$id)
    New-Item -ItemType Directory -Path $session -Force|Out-Null
    @("earlier","test-stem-exact`t84`t60`tChairs 1`t1`t3")|Set-Content -LiteralPath (Join-Path $root 'T5C-terrain-assets.tsv') -Encoding UTF8
    '{"T5C-terrain-assets.tsv":1,"T5C-world-assets.tsv":0}'|Set-Content -LiteralPath (Join-Path $session 'inventory-baseline.json') -Encoding UTF8
    "requested`tarchive_name`tstatus`tarchive_file_index`tarchive_offset","Chairs 1`tChairs 1`texact`t0`t100"|Set-Content -LiteralPath (Join-Path $session 'resolution.tsv') -Encoding ASCII
    $tokens=$null; $errors=$null
    [void][Management.Automation.Language.Parser]::ParseFile($script,[ref]$tokens,[ref]$errors)
    if($errors.Count){throw ($errors|ForEach-Object Message|Out-String)}
    Write-Host 'Launching noninteractive bench collector fixture'
    $stdout=Join-Path $root 'collector-stdout.txt'
    $stderr=Join-Path $root 'collector-stderr.txt'
    $child=Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList @('-NoProfile','-NonInteractive','-ExecutionPolicy','Bypass','-File',('"'+$script+'"'),'-CollectOnly','-NoUi','-SessionId',$id) -RedirectStandardOutput $stdout -RedirectStandardError $stderr -PassThru
    if(!$child.WaitForExit(30000)){
        $child.Kill();$child.WaitForExit()
        Get-Content -LiteralPath $stdout,$stderr
        throw 'Collector exceeded the noninteractive fixture timeout.'
    }
    Get-Content -LiteralPath $stdout,$stderr
    # Windows PowerShell may lose the exit-code handle for an already
    # terminated redirected process. Still fail on any reported nonzero
    # code or stderr; the actual manifest and ZIP are asserted below.
    if($null -ne $child.ExitCode -and $child.ExitCode -ne 0){throw "Collector failed: $($child.ExitCode)"}
    if((Get-Item -LiteralPath $stderr).Length -ne 0){throw 'Collector wrote stderr.'}
    $manifest=Get-Content -LiteralPath (Join-Path $session 'manifest.json') -Raw|ConvertFrom-Json
    if($manifest.confirmed -ne 0 -or $manifest.distinct_archive_resources -ne 1 -or $manifest.palette_source_variants_verified -ne 0){throw 'Partial session incorrectly classified'}
    if(@($manifest.inventory_stems).Count -ne 1 -or $manifest.inventory_stems[0] -cne 'test-stem-exact'){throw 'Inventory stem was not preserved'}
    if($manifest.inventory[0].provenance -ne 'appended-this-session'){throw 'Inventory provenance incorrect'}
    $zip=Join-Path $root ('T5C-Bancs-'+$id+'.zip')
    if(!(Test-Path -LiteralPath $zip)){throw 'Missing session archive'}
    Expand-Archive -LiteralPath $zip -DestinationPath (Join-Path $root 'unpacked')
    if(!(Test-Path -LiteralPath (Join-Path $root 'unpacked/manifest.json'))){throw 'Missing manifest in archive'}
} finally {Remove-Item -LiteralPath $root -Force -Recurse}
