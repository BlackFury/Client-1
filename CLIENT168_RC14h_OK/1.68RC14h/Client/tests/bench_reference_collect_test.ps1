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
    $ast=[Management.Automation.Language.Parser]::ParseFile($script,[ref]$tokens,[ref]$errors)
    if($errors.Count){throw ($errors|ForEach-Object Message|Out-String)}
    # Exercise SHA-256 without relying on Get-FileHash, and guard against
    # reintroducing cmdlets or constructors unavailable on PowerShell 3/4.
    $text=[IO.File]::ReadAllText($script)
    if($text -match '(?i)\bGet-FileHash\b|\bCompress-Archive\b|::new\s*\('){throw 'Collector uses newer PowerShell APIs.'}
    $hashFunction=$ast.Find({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq 'Get-ExecutableSha256'},$false)
    if(!$hashFunction){throw 'Missing SHA-256 helper'}
    . ([scriptblock]::Create($hashFunction.Extent.Text))
    $sample=Join-Path $root 'sha256-fixture.bin'
    [IO.File]::WriteAllBytes($sample,[Text.Encoding]::ASCII.GetBytes('abc'))
    if((Get-ExecutableSha256 $sample) -cne 'BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD'){throw 'Legacy SHA-256 mismatch'}
    # A nested capture must survive packaging. Exercise the legacy Bitmap
    # constructor without requiring a graphical desktop in the build runner.
    $capture=Join-Path $session 'capture-001'
    New-Item -ItemType Directory -Path $capture|Out-Null
    Add-Type -AssemblyName System.Drawing
    $bmp=New-Object -TypeName System.Drawing.Bitmap -ArgumentList @(16,12)
    try {$bmp.Save((Join-Path $capture 'fixture.bmp'),[Drawing.Imaging.ImageFormat]::Bmp)} finally {$bmp.Dispose()}
    "stable_projection`tzoom`tlogical_w`tlogical_h`twindow_w`twindow_h","1`t0`t16`t12`t16`t12"|Set-Content -LiteralPath (Join-Path $capture 'view.tsv') -Encoding ASCII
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
    if($manifest.capture.image_width -ne 16 -or $manifest.capture.image_height -ne 12 -or !$manifest.capture.projection_valid){throw 'Legacy capture reader failed'}
    if(@($manifest.inventory_stems).Count -ne 1 -or $manifest.inventory_stems[0] -cne 'test-stem-exact'){throw 'Inventory stem was not preserved'}
    if($manifest.inventory[0].provenance -ne 'appended-this-session'){throw 'Inventory provenance incorrect'}
    $zip=Join-Path $root ('T5C-Bancs-'+$id+'.zip')
    if(!(Test-Path -LiteralPath $zip)){throw 'Missing session archive'}
    Expand-Archive -LiteralPath $zip -DestinationPath (Join-Path $root 'unpacked')
    if(!(Test-Path -LiteralPath (Join-Path $root 'unpacked/manifest.json'))){throw 'Missing manifest in archive'}
    if(!(Test-Path -LiteralPath (Join-Path $root 'unpacked/capture-001/fixture.bmp'))){throw 'Missing nested capture in archive'}
} finally {Remove-Item -LiteralPath $root -Force -Recurse}
