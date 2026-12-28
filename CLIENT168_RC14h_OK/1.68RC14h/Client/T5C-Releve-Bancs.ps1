param([switch]$CollectOnly,[switch]$NoUi,[string]$SessionId)
$ErrorActionPreference='Stop'
$root=$PSScriptRoot
$sessionRoot=Join-Path $root 'T5C-reference-bancs'
$inventoryNames=@('T5C-terrain-assets.tsv','T5C-world-assets.tsv')
# Use .NET directly so the launcher also works with Windows PowerShell 3/4
# and installations without the optional modern archive module.
function Get-ExecutableSha256([string]$path) {
    $stream=[IO.File]::OpenRead($path)
    $sha=$null
    try {
        $sha=[Security.Cryptography.SHA256]::Create()
        return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','').ToUpperInvariant()
    } finally {
        if($sha){$sha.Dispose()}
        $stream.Dispose()
    }
}
function Write-SessionZip([string]$directory,[string]$destination) {
    $temporary=$destination+'.tmp'
    try {
        Add-Type -AssemblyName System.IO.Compression
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [IO.Compression.ZipFile]::CreateFromDirectory($directory,$temporary,[IO.Compression.CompressionLevel]::Optimal,$false)
        [IO.File]::Move($temporary,$destination)
    } catch {
        if(Test-Path -LiteralPath $temporary){Remove-Item -LiteralPath $temporary -Force -ErrorAction SilentlyContinue}
        throw ('Creation ZIP impossible (releve conserve dans '+$directory+'). '+$_.Exception.Message)
    }
}
function Count-Lines($name) {
    $p=Join-Path $root $name
    if(Test-Path -LiteralPath $p){return @(Get-Content -LiteralPath $p).Count};return 0
}
if(!$CollectOnly) {
    if(!(Test-Path -LiteralPath (Join-Path $root 'T4C.exe')) -or !(Test-Path -LiteralPath (Join-Path $root 't5c_wgpu_presenter.dll'))){throw 'Copie le ZIP client complet dans le dossier du jeu.'}
    $SessionId=[DateTime]::Now.ToString('yyyyMMdd-HHmmss')+'-'+[Guid]::NewGuid().ToString('N')
}
if($SessionId -notmatch '^[A-Za-z0-9][A-Za-z0-9-]{0,63}$'){throw 'Session ID invalide.'}
$session=Join-Path $sessionRoot ('session-'+$SessionId)
$archive=Join-Path $root ('T5C-Bancs-'+$SessionId+'.zip')
if(Test-Path -LiteralPath $archive){throw 'Archive deja presente; aucune ecriture sur une session archivee.'}
if(!$CollectOnly){
    New-Item -ItemType Directory -Path $sessionRoot -Force|Out-Null
    New-Item -ItemType Directory -Path $session|Out-Null
    $baseline=@{};foreach($n in $inventoryNames){$baseline[$n]=Count-Lines $n}
    $baseline|ConvertTo-Json|Set-Content -LiteralPath (Join-Path $session 'inventory-baseline.json') -Encoding UTF8
    $buildPath=Join-Path $root 'T5C-build-commit.txt'
    $env:T5C_BENCH_BUILD=if(Test-Path -LiteralPath $buildPath){(Get-Content -LiteralPath $buildPath -Raw).Trim()}else{'unknown'}
    $env:T5C_REFERENCE_BANCS='1';$env:T5C_BENCH_SESSION=$SessionId
    $env:T5C_WORLD_HD_INVENTORY='1';$env:T5C_WORLD_HD='0'
    $env:T5C_REFERENCE_ROCKDOOR1='0';$env:T5C_REFERENCE_ARMORSHOPSIGN='0'
    $env:T5C_WORLD_CAPTURE='0';$env:T5C_WORLD_GPU_LIVE='1';$env:T5C_RENDERER='wgpu';$env:T5C_WGPU_BORDERLESS='0'
    $env:T5C_NATIVE_VIEW='1';$env:T5C_VIEW_PERF_GUARD='0';$env:T5C_SCREENSHOT_CPU='0'
    [ordered]@{session=$SessionId;build=$env:T5C_BENCH_BUILD;executable_sha256=(Get-ExecutableSha256 (Join-Path $root 'T4C.exe'));
        start_utc=[DateTime]::UtcNow.ToString('o');output=$session}|ConvertTo-Json|Set-Content -LiteralPath (Join-Path $session 'launcher.json') -Encoding UTF8
    Write-Host 'Connecte-toi et place-toi face aux trois bancs du temple, zoom 0.'
    Write-Host 'Choisis un cadrage avec les trois bancs, le mur, le chemin, herbe et personnage.'
    Write-Host 'A l arret, agrandis ou reduis franchement la fenetre (au moins 100 px). Attends 2 secondes.'
    Write-Host 'Sans bouger, prends la capture avec la touche habituelle du jeu. Quitte normalement.'
    Write-Host "Sortie : $session"
    try {
        $p=Start-Process -FilePath (Join-Path $root 'T4C.exe') -ArgumentList @('--t5c-wgpu','--t5c-world-live') -WorkingDirectory $root -Wait -PassThru
        "client_exit_code=$($p.ExitCode)"|Set-Content -LiteralPath (Join-Path $session 'session-status.txt') -Encoding UTF8
    } catch {
        "client_launch_or_wait_error=$($_.Exception.Message)"|Set-Content -LiteralPath (Join-Path $session 'session-status.txt') -Encoding UTF8
        Write-Warning 'Client interrompu : conservation du releve partiel.'
    }
} elseif(!(Test-Path -LiteralPath $session -PathType Container)){throw 'Session absente.'}
Write-Host 'Collecte : lecture des preuves natives.'
function Read-Tsv([string]$path){
    if(Test-Path -LiteralPath $path -PathType Leaf){
        foreach($row in @(Import-Csv -LiteralPath $path -Delimiter "`t" -Encoding Default)){
            $clean=[ordered]@{}
            foreach($property in $row.PSObject.Properties){$clean[$property.Name]=[string]$property.Value}
            [pscustomobject]$clean
        }
    }
}
function Read-RootTsv([string]$name){Read-Tsv (Join-Path $session $name)}
function Png-Valid([string]$file,[int]$type){
    $p=Join-Path $session $file
    if(!(Test-Path -LiteralPath $p -PathType Leaf)){return $false}
    try {
        $b=[IO.File]::ReadAllBytes($p)
        if($b.Length -lt 33 -or $b.Length -gt 1024*1024){return $false}
        if([BitConverter]::ToString($b,0,8) -ne '89-50-4E-47-0D-0A-1A-0A' -or [Text.Encoding]::ASCII.GetString($b,12,4) -ne 'IHDR'){return $false}
        $w=[int64]$b[16]*16777216+[int64]$b[17]*65536+[int64]$b[18]*256+$b[19]
        $h=[int64]$b[20]*16777216+[int64]$b[21]*65536+[int64]$b[22]*256+$b[23]
        return ($w -eq 84 -and $h -eq 60 -and $b[24] -eq 8 -and $b[25] -eq $type)
    } catch {return $false}
}
# Inventory files are cumulative. Preserve exact original matching lines, with
# provenance and whether they were appended during THIS session.
$baselinePath=Join-Path $session 'inventory-baseline.json'
$baseline=if(Test-Path -LiteralPath $baselinePath){Get-Content -LiteralPath $baselinePath -Raw|ConvertFrom-Json}else{$null}
$inventory=@(foreach($n in $inventoryNames){
    $p=Join-Path $root $n; if(!(Test-Path -LiteralPath $p)){continue}
    $lines=[IO.File]::ReadAllLines($p);$first=0
    if($baseline){$prop=$baseline.PSObject.Properties[$n];if($prop){$first=[int]$prop.Value}}
    for($i=0;$i -lt $lines.Count;$i++){
        $v=$lines[$i] -split "`t"
        if($v.Count -ge 4 -and $v[3] -ceq 'Chairs 1'){
            $provenance=if(!$baseline){'baseline-unknown'}elseif($lines.Count -lt $first){'inventory-truncated'}elseif($i -ge $first){'appended-this-session'}else{'previous-session'}
            [pscustomobject]@{file=[string]$n;line=[int]($i+1);provenance=[string]$provenance;stem=[string]$v[0];width=[string]$v[1];height=[string]$v[2];name=[string]$v[3];original_line=[string]$lines[$i]}
        }
    }
})
foreach($n in $inventoryNames){
    $rows=@($inventory|Where-Object {$_.file -eq $n})
    $out=Join-Path $session ($n.Replace('.tsv','-extrait.tsv'))
    if($rows.Count){$rows|ForEach-Object {$_.original_line}|Set-Content -LiteralPath $out -Encoding UTF8}
    else{"# aucune ligne Chairs 1 retrouvee dans $n"|Set-Content -LiteralPath $out -Encoding UTF8}
}
Write-Host 'Collecte : extraits inventaire ecrits.'
$stems=@($inventory|Where-Object {$_.width -eq '84' -and $_.height -eq '60' -and $_.stem}|Select-Object -ExpandProperty stem -Unique)
$start=@(Read-RootTsv 'startup.tsv')
$started=@($start|Where-Object {$_.protocol -eq 'bancs-v1' -and $_.session -eq $SessionId -and $_.inventory -eq '1'}).Count -gt 0
$resolution=@(Read-RootTsv 'resolution.tsv')
$exact=@($resolution|Where-Object {$_.status -eq 'exact' -and $_.archive_name -ceq 'Chairs 1'}).Count -gt 0
$source=@(Read-RootTsv 'sources.tsv')
$runtime=@(Read-RootTsv 'runtime.tsv')
$rawPlacements=@(Read-RootTsv 'terrain-placements.tsv')
$sources=@(foreach($s in $source){
    $prefix='bench-source-{0:000}' -f [int]$s.source_id
    $file=$prefix+'-source.png';$palette=$prefix+'-palette.rgb'
    $palPath=Join-Path $session $palette
    $valid=$exact -and $s.status -eq 'OK' -and $s.width -eq '84' -and $s.height -eq '60' -and (Png-Valid $file 6) -and
        (Png-Valid ($prefix+'-source-coverage.png') 0) -and (Png-Valid ($prefix+'-shadow-coverage.png') 0) -and (Png-Valid ($prefix+'-color-coverage.png') 0) -and
        (Test-Path -LiteralPath $palPath -PathType Leaf) -and ((Get-Item -LiteralPath $palPath).Length -eq 768)
    [pscustomobject]@{metadata=$s;verified=$valid;file=if(Test-Path -LiteralPath (Join-Path $session $file)){$file}else{$null};
       palette=$palette;color_mask=$prefix+'-color-coverage.png';effective_source_mask=$prefix+'-source-coverage.png';shadow_mask=$prefix+'-shadow-coverage.png';inventory_stems=$stems}
})
$verified=@($sources|Where-Object {$_.verified})
# Latest screenshot with valid projection preferred; otherwise preserve the
# last manual capture, explicitly without a proven surface-to-screen link.
Write-Host 'Collecte : identification des captures.'
$captures=@(foreach($d in @(Get-ChildItem -LiteralPath $session -Directory -Filter 'capture-*'|Sort-Object Name)){
    $view=Read-Tsv (Join-Path $d.FullName 'view.tsv')|Select-Object -Last 1
    $bmp=Get-ChildItem -LiteralPath $d.FullName -File -Filter '*.bmp'|Sort-Object LastWriteTimeUtc -Descending|Select-Object -First 1
    $visible=@(Read-Tsv (Join-Path $d.FullName 'visible.tsv'))
    if($bmp){[pscustomobject]@{folder=$d;view=$view;bmp=$bmp;visible=$visible;stable=($view.stable_projection -eq '1' -and $view.zoom -eq '0')}}
})
$chosen=$captures|Where-Object {$_.stable -and $_.visible.Count -ge 3}|Select-Object -Last 1
if(!$chosen){$chosen=$captures|Select-Object -Last 1}
$points=@();$candidateRects=@();$chosenMeta=$null;$annotated=$null
if($chosen){
  Add-Type -AssemblyName System.Drawing
  $image=$null
  try {
    $image=New-Object -TypeName System.Drawing.Bitmap -ArgumentList @($chosen.bmp.FullName)
    $iw=$image.Width;$ih=$image.Height;$vw=[int]$chosen.view.logical_w;$vh=[int]$chosen.view.logical_h
    $projectable=$chosen.stable -and $vw -gt 0 -and $vh -gt 0 -and $iw -eq [int]$chosen.view.window_w -and $ih -eq [int]$chosen.view.window_h
    # Match present_viewport: <=2% rounding error fills the drawable; otherwise aspect fit.
    if($projectable){
      $a=[int64]$vw*$ih;$b=[int64]$iw*$vh;$pw=$iw;$ph=$ih
      if([Math]::Abs($a-$b) -gt [Math]::Min($a,$b)/50.0){
        if($b -gt $a){$pw=[Math]::Max(1,[Math]::Floor($ih*$vw/$vh))}
        else{$ph=[Math]::Max(1,[Math]::Floor($iw*$vh/$vw))}
      }
      $ox=[Math]::Floor(($iw-$pw)/2);$oy=[Math]::Floor(($ih-$ph)/2)
      $candidateRects=@(foreach($r in $chosen.visible){
        [pscustomobject]@{row=$r;left=$ox+[double]$r.view_l*$pw/$vw;top=$oy+[double]$r.view_t*$ph/$vh;
            right=$ox+[double]$r.view_r*$pw/$vw;bottom=$oy+[double]$r.view_b*$ph/$vh}
      })
    }
    $chosenMeta=[ordered]@{original=$chosen.folder.Name+'/'+$chosen.bmp.Name;image_width=$iw;image_height=$ih;view=$chosen.view;
        projection_valid=$projectable;visible_candidates=$candidateRects.Count}
    if(!$NoUi){
      Add-Type -AssemblyName System.Windows.Forms
      $form=New-Object -TypeName System.Windows.Forms.Form;$form.Text='T5C - Releve des trois bancs'
      $area=[Windows.Forms.Screen]::PrimaryScreen.WorkingArea
      $form.Width=[Math]::Min(1400,$area.Width-80);$form.Height=[Math]::Min(900,$area.Height-70)
      $form.StartPosition='CenterScreen'
      $label=New-Object -TypeName System.Windows.Forms.Label;$label.Dock='Top';$label.Height=44
      $label.Text='Clique au centre du premier banc (gauche), du deuxieme, puis du troisieme. Fermer = releve partiel.'
      $picture=New-Object -TypeName System.Windows.Forms.PictureBox;$picture.Dock='Fill';$picture.SizeMode='Zoom';$picture.Image=$image
      $picked=New-Object -TypeName 'System.Collections.Generic.List[object]'
      $picture.Add_MouseClick({
        param($sender,$eventArgs)
        $scale=[Math]::Min($picture.ClientSize.Width/$iw,$picture.ClientSize.Height/$ih)
        if($scale -le 0){return}
        $xx=($eventArgs.X-($picture.ClientSize.Width-$iw*$scale)/2)/$scale
        $yy=($eventArgs.Y-($picture.ClientSize.Height-$ih*$scale)/2)/$scale
        if($xx -lt 0 -or $yy -lt 0 -or $xx -ge $iw -or $yy -ge $ih){return}
        if($picked.Count -gt 0 -and $xx -le $picked[$picked.Count-1].x){
            $label.Text='Le clic doit etre a droite du precedent. Recommence ce clic.';return
        }
        $picked.Add([pscustomobject]@{x=[int]$xx;y=[int]$yy})
        $label.Text="Repere $($picked.Count)/3 enregistre."
        if($picked.Count -eq 3){$form.Close()}
      })
      $form.Controls.Add($picture);$form.Controls.Add($label)
      [void]$form.ShowDialog()
      $picture.Image=$null;$form.Dispose()
      $points=@($picked.ToArray())
    }
    if($points.Count){
      $copy=New-Object -TypeName System.Drawing.Bitmap -ArgumentList @($image);$g=[Drawing.Graphics]::FromImage($copy)
      $font=New-Object -TypeName System.Drawing.Font -ArgumentList @('Arial',[single]18,[Drawing.FontStyle]::Bold);$pen=New-Object -TypeName System.Drawing.Pen -ArgumentList @([Drawing.Color]::Gold,[single]3)
      try {
        for($i=0;$i -lt $points.Count;$i++){
          $point=$points[$i];$g.DrawEllipse($pen,$point.x-14,$point.y-14,28,28)
          $g.DrawString(([string]($i+1)),$font,[Drawing.Brushes]::Gold,[single]($point.x+15),[single]($point.y-20))
        }
        $annotated='contexte-annote.png'
        $copy.Save((Join-Path $session $annotated),[Drawing.Imaging.ImageFormat]::Png)
      } finally {$pen.Dispose();$font.Dispose();$g.Dispose();$copy.Dispose()}
    }
  } catch {Write-Warning ('Capture ou annotation incomplete : '+$_.Exception.Message)}
  finally {if($image){$image.Dispose()}}
}
$seenPlacements=@{}
$placements=@(for($i=0;$i -lt $points.Count;$i++){
    $pt=$points[$i];$matches=@($candidateRects|Where-Object {$pt.x -ge $_.left -and $pt.x -lt $_.right -and $pt.y -ge $_.top -and $pt.y -lt $_.bottom})
    $hit=if($matches.Count -eq 1){$matches[0].row}else{$null}
    $duplicate=$false
    if($hit){
        $pk="$($hit.generation)|$($hit.world)|$($hit.map_x)|$($hit.map_y)|$($hit.anchor_x)|$($hit.anchor_y)|$($hit.variant)"
        if($seenPlacements.ContainsKey($pk)){$duplicate=$true}else{$seenPlacements[$pk]=$true}
    }
    $matchSources=if($hit){@($verified|Where-Object {$_.metadata.palette_fnv -eq $hit.palette_fnv})}else{@()}
    $link=if($matchSources.Count -eq 1){$matchSources[0].file}elseif($hit -and $verified.Count -eq 1){$verified[0].file}else{$null}
    $linkStatus=if($duplicate){'duplicate-placement'}elseif(!$hit){'no-unique-projected-placement'}elseif($matchSources.Count -eq 1){'palette-match'}elseif($verified.Count -eq 1){'unique-source-palette-unconfirmed'}else{'source-ambiguous-or-unavailable'}
    [pscustomobject]@{repere=$i+1;pixel_x=$pt.x;pixel_y=$pt.y;confirmed=($null -ne $hit -and $exact -and !$duplicate);placement=$hit;source_file=$link;source_link_status=$linkStatus;inventory_stems=$stems}
})
$confirmed=@($placements|Where-Object {$_.confirmed}).Count
$record=Join-Path $session 'Chairs-1-archive-record.bin'
$manifest=[ordered]@{schema='T5C-bancs-v1';session=$SessionId;startup_verified=$started;startup=$start;archive_resolution=$resolution;
    distinct_archive_resources=if($exact){1}else{0};palette_source_variants_verified=$verified.Count;sources=$sources;runtime=$runtime;
    original_archive_record=if(Test-Path -LiteralPath $record){'Chairs-1-archive-record.bin (28 byte original header + packed bytes read by the archive reader)'}else{$null};
    inventory=$inventory;inventory_stems=$stems;stem_status=if($stems.Count){'read-from-inventory'}else{'missing-not-invented'};
    observed_draw_rows=$rawPlacements.Count;capture=$chosenMeta;annotated_copy=$annotated;placements=$placements;confirmed=$confirmed;expected=3;
    hd=[ordered]@{path='map-assembly lpFractalSurface -> lpSmoothSurface2 -> lpPreLightSurface';replaceable_now=$false;
      reason='target-not-prelight: current resident sprite HD replacement does not intercept cached terrain draws';
      master=if($verified.Count){'336 x 240 px (4x84x60)'}else{'pending verified 84x60 source'};
      future='Tileset.cpp SPEC_MARBLE_BANC and SPEC_MARBLE_BANC_I / terrain assembly. A name-wide replacement affects all occurrences; per-location needs placement key. Preserve mirror, offsets, clipping and light.'}}
Write-Host 'Collecte : ecriture du manifeste (donnees uniquement).'
$manifest|ConvertTo-Json -Depth 6|Set-Content -LiteralPath (Join-Path $session 'manifest.json') -Encoding UTF8
$bilan=@(
 'T5C - Bancs exterieurs du temple de Lighthaven'
 "Session : $SessionId"
 "Mode recu par le client + inventaire : $started"
 "Ressources distinctes resolues exactement : $($manifest.distinct_archive_resources)"
 "Variantes source verifiees : $($verified.Count)"
 "Placements confirmes sur 3 : $confirmed/3 (clic visuel + projection terrain stable et ressource exacte)"
 "Dessins terrain observes (rectangles, dont decoupes) : $($rawPlacements.Count)"
 "Stem(s) observes : $($stems -join '; '); etat : $($manifest.stem_status)"
 'RAW/ZIP : ombres incorporees non separables. NCK : masque des ombres separe. Couverture runtime RAW = cle RGB565 effective, pas alpha pre-multiplie.'
 'Les fichiers source ne sont pas des remplacements HD. Un remplacement par nom serait global; terrain actuel hors pipeline HD prelight.'
 'Si la projection est absente, revenir devant les bancs, zoom 0, redimensionner la fenetre sans bouger, attendre et prendre une nouvelle capture.'
)
if(!$chosen){$bilan+='Capture manquante : joindre une capture manuelle ou refaire la session.'}
if(!$started){$bilan+='Mode non confirme : verifier que la bonne compilation a ete lancee.'}
if(!$verified.Count){$bilan+='Source PNG non validee : consulter sources.tsv, resolution.tsv et la sauvegarde ciblee archive-record si presente.'}
if($confirmed -lt 3){$bilan+='Releve partiel : aucune occurrence manquante n est inventee.'}
$bilan|Set-Content -LiteralPath (Join-Path $session 'bilan.txt') -Encoding UTF8
$bilan|ForEach-Object {Write-Host $_}
Write-SessionZip $session $archive
Write-Host "Archive a transmettre : $archive"
