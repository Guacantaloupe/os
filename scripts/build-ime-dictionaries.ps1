param(
    [switch]$Force
)

# Build the compact IME dictionaries and popup glyph font from the open
# lexical sources.  Sources are cached under build/ime-sources; generated
# files are written to build/ime-dicts.  The resulting files are staged into
# the fresh /data image by scripts/test-desktop-language-qemu.ps1.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$sources = Join-Path $root 'build/ime-sources'
$output = Join-Path $root 'build/ime-dicts'
New-Item -ItemType Directory -Force -Path $sources | Out-Null

$downloads = @{
    'cedict.gz' = 'https://www.mdbg.net/chinese/export/cedict/cedict_1_0_ts_utf-8_mdbg.txt.gz'
    'jieba-dict.txt' = 'https://raw.githubusercontent.com/fxsjy/jieba/master/jieba/dict.txt'
    'edict2.gz' = 'https://www.edrdg.org/pub/Nihongo/edict2.gz'
    'ko_50k.txt' = 'https://raw.githubusercontent.com/hermitdave/FrequencyWords/master/content/2018/ko/ko_50k.txt'
    'vi_50k.txt' = 'https://raw.githubusercontent.com/hermitdave/FrequencyWords/master/content/2018/vi/vi_50k.txt'
    'unifont.hex.gz' = 'https://unifoundry.com/pub/unifont/unifont-15.1.05/font-builds/unifont-15.1.05.hex.gz'
}
foreach ($name in $downloads.Keys) {
    $path = Join-Path $sources $name
    if ((Test-Path -LiteralPath $path) -and -not $Force) { continue }
    Write-Output "Downloading $name"
    Invoke-WebRequest -Uri $downloads[$name] -OutFile $path -UseBasicParsing -TimeoutSec 180
}
& python scripts/build-ime-dictionaries.py --sources $sources --output $output
if ($LASTEXITCODE) { throw 'IME dictionary build failed.' }
$summary = Join-Path $output 'summary.json'
if (Test-Path -LiteralPath $summary) {
    Write-Output "IME dictionaries built: $summary"
}
