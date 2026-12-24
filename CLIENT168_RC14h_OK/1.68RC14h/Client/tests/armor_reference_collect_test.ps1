param([string]$Collector)
$ErrorActionPreference='Stop'
$root=Join-Path $env:RUNNER_TEMP ('t5c-armor-collector-'+[Guid]::NewGuid().ToString('N'))
$session=Join-Path $root 'T5C-reference-armurerie\session-fixture'
New-Item -ItemType Directory -Force -Path $session | Out-Null
Copy-Item -LiteralPath $Collector -Destination (Join-Path $root 'T5C-Releve-Armurerie.ps1')
$stem='s-36346b41726d6f7253686f705369676e2d61-60x51'
$png='iVBORw0KGgoAAAANSUhEUgAAADwAAAAzCAYAAADLqmunAAAAWUlEQVR4nO3PQREAIRDAMLQg7sRhEmTcTDeP/pu1v3Mntf4eAAYGBgYGBp4TcD3gesD1gOsB1wOuB1wPuB5wPeB6wPWA6wHXA64HXA+4HnA94HrA9YDrjQM/Iw8zO4HGPbQAAAAASUVORK5CYII='
$mask='iVBORw0KGgoAAAANSUhEUgAAADwAAAAzCAAAAADuwTR7AAAAJElEQVR4nO3LMQ0AAAwDoPo33YrYt8BPehBZlmVZlmVZlh/mAb516LLtTzpGAAAAAElFTkSuQmCC'
[IO.File]::WriteAllBytes((Join-Path $session ($stem+'-source.png')),[Convert]::FromBase64String($png))
[IO.File]::WriteAllBytes((Join-Path $session ($stem+'-source-coverage.png')),[Convert]::FromBase64String($mask))
[IO.File]::WriteAllBytes((Join-Path $session ($stem+'-shadow-coverage.png')),[Convert]::FromBase64String($mask))
[IO.File]::WriteAllBytes((Join-Path $session ($stem+'-palette.rgb')),(New-Object byte[] 768))
@("index	requested	archive_name	status","0	64kArmorShopSign-a	64kArmorShopSign-a	exact") | Set-Content -LiteralPath (Join-Path $session 'resolution.tsv') -Encoding Ascii
@("index	name	stem	width	height	source_mode	off_x1	off_y1	off_x2	off_y2	transparency	transparent_index	palette	palette_fnv	status	file","0	64kArmorShopSign-a	$stem	60	51	RAW	-10	2	10	2	1	0	fixture	12345678	OK	$stem-source.png") | Set-Content -LiteralPath (Join-Path $session 'source.tsv') -Encoding Ascii
@("index	name	surface	hd_path","0	64kArmorShopSign-a	prelight	candidate:budget-and-ownership-unverified") | Set-Content -LiteralPath (Join-Path $session 'placements.tsv') -Encoding Ascii
& (Join-Path $root 'T5C-Releve-Armurerie.ps1') -CollectOnly -SessionId fixture
$manifest=@(Import-Csv -LiteralPath (Join-Path $session 'manifest.tsv') -Delimiter "`t")
if ($manifest.Count -ne 17 -or $manifest[0].source_verified -ne 'True' -or $manifest[0].nonempty_prelight_placement -ne 'True' -or
    $manifest[0].resident_capture -ne 'False' -or $manifest[1].source_verified -ne 'False' -or $manifest[16].expected_height -ne '51' -or
    $manifest[0].off_x1 -ne '-10') {throw 'Collector did not distinguish original source, placement, capture and missing frames.'}
$archive=Join-Path $session 'T5C-ArmorShopSign-reference.zip'
if (!(Test-Path -LiteralPath $archive)) {throw 'Collector archive missing.'}
Expand-Archive -LiteralPath $archive -DestinationPath (Join-Path $root 'expanded')
if (!(Test-Path -LiteralPath (Join-Path $root 'expanded\manifest.tsv'))) {throw 'Manifest missing from archive.'}
Write-Host 'Armor sign collector: 17 distinct expected records, one exact synthetic PNG, missing frames, offsets, placement and ZIP PASS'
Remove-Item -LiteralPath $root -Recurse -Force
