param([switch]$CollectOnly,[string]$SessionId)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$heights = @(51,50,48,47,47,47,48,50,53,53,53,52,51,50,50,50,51)
$referenceRoot = Join-Path $root 'T5C-reference-armurerie'
if ($CollectOnly) {
    if ($SessionId -notmatch '^[A-Za-z0-9][A-Za-z0-9-]{0,63}$') { throw 'Invalid session ID.' }
} else {
    if (!(Test-Path -LiteralPath (Join-Path $root 'T4C.exe')) -or !(Test-Path -LiteralPath (Join-Path $root 't5c_wgpu_presenter.dll'))) {
        throw 'Copy the whole Windows client package into the game directory.'
    }
    $SessionId = [DateTime]::Now.ToString('yyyyMMdd-HHmmss') + '-' + [Guid]::NewGuid().ToString('N')
}
$session = Join-Path $referenceRoot ('session-' + $SessionId)
$archive = Join-Path $session 'T5C-ArmorShopSign-reference.zip'
if (Test-Path -LiteralPath $archive) { throw 'This session is already archived; no previous report will be overwritten.' }
if ($CollectOnly) {
    if (!(Test-Path -LiteralPath $session -PathType Container)) { throw 'Session does not exist.' }
} else {
    New-Item -ItemType Directory -Path $referenceRoot -Force | Out-Null
    New-Item -ItemType Directory -Path $session | Out-Null
    # Only the launched process inherits these settings. Never change mods/enabled.txt.
    $env:T5C_REFERENCE_ROCKDOOR1 = '0'
    $env:T5C_REFERENCE_ARMORSHOPSIGN = '1'
    $env:T5C_ARMOR_REFERENCE_SESSION = $SessionId
    $env:T5C_WORLD_HD = '0'
    $env:T5C_WORLD_HD_INVENTORY = '0'
    $env:T5C_WORLD_CAPTURE = '0'
    $env:T5C_WORLD_GPU_LIVE = '1'
    $env:T5C_RENDERER = 'wgpu'
    $env:T5C_WGPU_BORDERLESS = '0'
    Write-Host 'Connecte-toi, place-toi devant une enseigne de l armurerie, zoom 0.'
    Write-Host 'Reste immobile et attends le mouvement de l enseigne (la reprise peut etre aleatoire).'
    Write-Host 'Prends une capture en jeu sans zoom, puis quitte normalement le client.'
    Write-Host "Session : $session"
    $startUtc = [DateTime]::UtcNow
    try {
        $game = Start-Process -FilePath (Join-Path $root 'T4C.exe') -ArgumentList @('--t5c-wgpu','--t5c-world-live') -WorkingDirectory $root -Wait -PassThru
        "client_exit_code=$($game.ExitCode)" | Set-Content -LiteralPath (Join-Path $session 'session-status.txt') -Encoding UTF8
    } catch {
        "client_launch_or_wait_error=$($_.Exception.Message)" | Set-Content -LiteralPath (Join-Path $session 'session-status.txt') -Encoding UTF8
        Write-Warning 'Client interrupted. Collecting all completed files.'
    }
    $screenDir = Join-Path $root 'ScreenShot'
    if (Test-Path -LiteralPath $screenDir -PathType Container) {
        $screen = Get-ChildItem -LiteralPath $screenDir -File -Filter 'img*.bmp' |
            Where-Object { $_.LastWriteTimeUtc -ge $startUtc } | Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
        if ($screen) { Copy-Item -LiteralPath $screen.FullName -Destination (Join-Path $session ('context-' + $screen.Name)) }
    }
}

function Read-Tsv([string]$name) {
    $path = Join-Path $session $name
    if (Test-Path -LiteralPath $path -PathType Leaf) { Import-Csv -LiteralPath $path -Delimiter "`t" -Encoding Default }
}
function Test-Png([string]$file,[int]$height,[int]$colorType) {
    $path = Join-Path $session $file
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
    try {
        $bytes = [IO.File]::ReadAllBytes($path)
        if ($bytes.Length -lt 33 -or $bytes.Length -gt 1024*1024) {return $false}
        if ([BitConverter]::ToString($bytes,0,8) -ne '89-50-4E-47-0D-0A-1A-0A' -or
            [Text.Encoding]::ASCII.GetString($bytes,12,4) -ne 'IHDR') {return $false}
        $w = [int64]$bytes[16]*16777216 + [int64]$bytes[17]*65536 + [int64]$bytes[18]*256 + [int64]$bytes[19]
        $h = [int64]$bytes[20]*16777216 + [int64]$bytes[21]*65536 + [int64]$bytes[22]*256 + [int64]$bytes[23]
        if ($w -ne 60 -or $h -ne $height -or $bytes[24] -ne 8 -or $bytes[25] -ne $colorType) {return $false}
        Add-Type -AssemblyName System.Drawing
        $image = [System.Drawing.Image]::FromFile($path)
        try { return ($image.Width -eq 60 -and $image.Height -eq $height) } finally { $image.Dispose() }
    } catch {return $false}
}

$resolution = @(Read-Tsv 'resolution.tsv')
$source = @(Read-Tsv 'source.tsv')
$runtime = @(Read-Tsv 'runtime.tsv')
$placement = @(Read-Tsv 'placements.tsv')
$submission = @(Read-Tsv 'submissions.tsv')
$capture = @(Read-Tsv 'capture.tsv')
$events = @(Read-Tsv 'animation.tsv')

$manifest = @(
    for ($i=0; $i -lt 17; $i++) {
        $h = $heights[$i]; $name = '64kArmorShopSign-' + [char](97+$i)
        $stem = 's-36346b41726d6f7253686f705369676e2d{0:x2}-60x{1}' -f (97+$i),$h
        $resRows = @($resolution | Where-Object { $_.index -eq "$i" })
        $res = $resRows | Where-Object { $_.status -eq 'exact' } | Select-Object -First 1
        if (!$res) {$res = $resRows | Select-Object -First 1}
        $srcRows = @($source | Where-Object { $_.index -eq "$i" })
        $src = $srcRows | Where-Object {$_.status -eq 'OK'} | Select-Object -First 1
        if (!$src) {$src = $srcRows | Select-Object -First 1}
        $rtRows = @($runtime | Where-Object {$_.index -eq "$i"})
        $rt = $rtRows | Where-Object {$_.mask_status -eq 'OK'} | Select-Object -First 1
        if (!$rt) {$rt = $rtRows | Select-Object -First 1}
        $png = Test-Png ($stem+'-source.png') $h 6
        $mask = Test-Png ($stem+'-source-coverage.png') $h 0
        $shadow = Test-Png ($stem+'-shadow-coverage.png') $h 0
        $runtimeMask = Test-Png ($stem+'-runtime-coverage.png') $h 0
        $palettePath = Join-Path $session ($stem+'-palette.rgb')
        $palette = (Test-Path -LiteralPath $palettePath -PathType Leaf) -and ((Get-Item -LiteralPath $palettePath).Length -eq 768)
        $verified = $res.status -eq 'exact' -and $src.status -eq 'OK' -and $src.name -ceq $name -and $src.stem -ceq $stem -and
            $src.width -eq '60' -and $src.height -eq "$h" -and $png -and $mask -and $shadow -and $palette
        $observed = @($placement | Where-Object {$_.index -eq "$i" -and $_.surface -eq 'prelight'}).Count -gt 0
        $submitted = @($submission | Where-Object {$_.index -eq "$i"}).Count -gt 0
        $captured = @($capture | Where-Object {$_.index -eq "$i"}).Count -gt 0
        $pathEvidence = @($placement | Where-Object {$_.index -eq "$i"} | Select-Object -ExpandProperty hd_path -Unique) -join ';'
        $sourceFile = if ($png) { $stem+'-source.png' } else { '' }
        $sourceStatus = if ($src) {$src.status} else {'not-decoded-or-not-observed'}
        $geometry = if ($src) {$src} else {$rt}
        [pscustomobject][ordered]@{
            index=$i; requested=$name; archive_name=$res.archive_name; resolution_status=$res.status
            stem=$stem; expected_width=60; expected_height=$h; actual_width=$geometry.width; actual_height=$geometry.height
            source_file=$sourceFile; source_mode=$src.source_mode; runtime_name=$rt.runtime_name; runtime_mode=$rt.runtime_mode
            off_x1=$geometry.off_x1; off_y1=$geometry.off_y1; off_x2=$geometry.off_x2; off_y2=$geometry.off_y2
            transparency=$src.transparency; transparent_index=$src.transparent_index; palette=$src.palette; palette_fnv=$src.palette_fnv
            palette_variants=(@($srcRows | Select-Object -ExpandProperty palette_fnv -Unique) -join ';')
            source_status=$sourceStatus
            source_png_valid=$png; coverage_valid=$mask; shadow_valid=$shadow; palette_valid=$palette; source_verified=$verified
            runtime_mask_status=$rt.mask_status; runtime_mask_valid=$runtimeMask
            submitted=$submitted; nonempty_prelight_placement=$observed; resident_capture=$captured; hd_path=$pathEvidence
        }
    }
)
$manifest | Export-Csv -LiteralPath (Join-Path $session 'manifest.tsv') -Delimiter "`t" -Encoding UTF8 -NoTypeInformation
$ok = @($manifest | Where-Object source_verified).Count
$observedCount = @($manifest | Where-Object nonempty_prelight_placement).Count
$submittedCount = @($manifest | Where-Object submitted).Count
$captureCount = @($manifest | Where-Object resident_capture).Count
$missing = @($manifest | Where-Object { !$_.source_verified } | Select-Object -ExpandProperty requested) -join ', '
$notSeen = @($manifest | Where-Object { !$_.nonempty_prelight_placement } | Select-Object -ExpandProperty requested) -join ', '
$summary = @(
    'T5C - Armurerie - relevé du client'
    "Session : $SessionId"
    "Sources vérifiées : $ok/17 (PNG RGBA8 + couverture + ombre + palette, dimensions exactes)"
    "Images soumises : $submittedCount/17"
    "Placements non vides prelight observés : $observedCount/17 (pas une preuve de visibilité à l'écran)"
    "Captures retenues dans le lot GPU : $captureCount/17 (pas une preuve de substitution HD)"
    "Événements d'animation : $($events.Count) (segments séparés, durées observées seulement)"
    "Sources manquantes/non validées : $missing"
    "Images non observées en placement : $notSeen"
    'RAW/ZIP : ombres déjà incorporées impossibles à séparer automatiquement. NCK : ombres identifiables dans le masque dédié.'
    'L alpha source est droit, sRGB, la couverture runtime est séparée si disponible.'
    'Ordre de chargement a..q et ordre réel ne doivent pas être confondus. La reprise du mouvement est aléatoire dans le code historique.'
    'Point d ancrage = position passée à DrawSpriteN (avant offsets), pas un pivot artistique inventé.'
    'Si la capture de contexte manque, joindre séparément une capture sans zoom de la même enseigne.'
)
$summary | Set-Content -LiteralPath (Join-Path $session 'bilan.txt') -Encoding UTF8
$summary | ForEach-Object { Write-Host $_ }
$files = @(Get-ChildItem -LiteralPath $session -File | Select-Object -ExpandProperty FullName)
Compress-Archive -LiteralPath $files -DestinationPath $archive
Write-Host ""
Write-Host "Archive a transmettre : $archive"
