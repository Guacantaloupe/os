param(
    [string]$OutputDirectory = 'build/windows-kernel-layout-verification',
    [string]$EvidenceOutputDir = '',
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$WdkPackageVersion = '10.0.26100.6584',
    [string]$WdkCacheDir = 'build/wdk-cache',
    [bool]$EnableWdkNuGetDownload = $true,
    [string]$KernelPe = 'C:\Windows\System32\ntoskrnl.exe',
    [string]$KernelPdb = '',
    [string]$SymbolCacheDir = 'build/pdb-cache',
    [bool]$AllowSymbolDownload = $true,
    [string]$SymbolBaseUrl = 'https://msdl.microsoft.com/download/symbols',
    [string]$RequireBuild = '',
    [string]$BaseSdkInclude = 'C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0',
    [string]$Python = 'python'
)

# Reproducible offline/online layout verification wrapper. Downloads (when enabled)
# only go into gitignored build/ caches; evidence export contains JSON/Markdown only,
# never Microsoft PDB or PE bytes. Never executes a Windows kernel or .sys/.exe driver.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root

$outFull = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $outFull | Out-Null

$wdkInc = Join-Path ([IO.Path]::GetFullPath((Join-Path $root $WdkCacheDir))) "wdk-$WdkPackageVersion"
$wdkNupkg = Join-Path ([IO.Path]::GetFullPath((Join-Path $root $WdkCacheDir))) `
    "microsoft.windows.wdk.x64.$WdkPackageVersion.nupkg"
if (-not (Test-Path -LiteralPath (Join-Path $wdkInc 'km/ntddk.h'))) {
    if (-not $EnableWdkNuGetDownload) {
        throw "WDK headers not cached at $wdkInc and EnableWdkNuGetDownload is false"
    }
    New-Item -ItemType Directory -Force -Path $wdkInc | Out-Null
    $pkgUrl = "https://api.nuget.org/v3-flatcontainer/microsoft.windows.wdk.x64/$WdkPackageVersion/microsoft.windows.wdk.x64.$WdkPackageVersion.nupkg"
    Write-Output "Downloading official WDK NuGet package: $pkgUrl"
    $dlCode = @"
import sys, pathlib, urllib.request, zipfile, hashlib, json
url = sys.argv[1]
pkg = pathlib.Path(sys.argv[2])
out = pathlib.Path(sys.argv[3])
if not pkg.exists():
    with urllib.request.urlopen(url, timeout=120) as r, open(pkg, 'wb') as f:
        while True:
            b = r.read(1024 * 1024)
            if not b:
                break
            f.write(b)
data = pkg.read_bytes()
z = zipfile.ZipFile(pkg)
count = 0
for n in z.namelist():
    if n.startswith('c/Include/10.0.26100.0/') and not n.endswith('/'):
        dest = out / n[len('c/Include/10.0.26100.0/'):]
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(z.read(n))
        count += 1
meta = {'url': url, 'size': len(data), 'sha256': hashlib.sha256(data).hexdigest(),
        'extracted_include_files': count}
pkg.with_suffix('.provenance.json').write_text(json.dumps(meta, indent=2), encoding='utf-8')
print(json.dumps(meta))
"@
    & $Python '-c' $dlCode $pkgUrl $wdkNupkg $wdkInc
    if ($LASTEXITCODE -ne 0) { throw 'WDK NuGet download/extraction failed' }
}

$pdbFull = $null
$symbolUrl = ''
if ($KernelPdb) {
    $pdbFull = (Resolve-Path -LiteralPath $KernelPdb).Path
} else {
    $keyJson = & $Python '-c' `
        "import importlib.util, sys, json; s=importlib.util.spec_from_file_location('vl', r'scripts/verify-windows-kernel-layout.py'); m=importlib.util.module_from_spec(s); s.loader.exec_module(m); info=m.read_pe_info(__import__('pathlib').Path(sys.argv[1])); r=info['rsds'][0]; print(json.dumps({'key': m.guid_symbol_key(r['guid'], r['age']), 'name': r['pdb_name'].replace(chr(92), '/').split('/')[-1], 'guid': r['guid'], 'age': r['age']}))" `
        $KernelPe
    if ($LASTEXITCODE -ne 0 -or -not $keyJson) { throw 'Failed to read PE RSDS for symbol lookup' }
    $keyInfo = $keyJson | ConvertFrom-Json
    $symKey = $keyInfo.key
    $pdbName = $keyInfo.name
    $symDir = Join-Path ([IO.Path]::GetFullPath((Join-Path $root $SymbolCacheDir))) "$pdbName\$symKey"
    New-Item -ItemType Directory -Force -Path $symDir | Out-Null
    $pdbFull = Join-Path $symDir $pdbName
    $symbolUrl = "$SymbolBaseUrl/$pdbName/$symKey/$pdbName"
    if (-not (Test-Path -LiteralPath $pdbFull)) {
        if (-not $AllowSymbolDownload) {
            throw "PDB not cached at $pdbFull and AllowSymbolDownload is false"
        }
        Write-Output "Downloading matching PDB by PE RSDS key: $symbolUrl"
        & $Python '-c' `
            "import sys, urllib.request; urllib.request.urlretrieve(sys.argv[1], sys.argv[2]); print('saved', sys.argv[2])" `
            $symbolUrl $pdbFull
        if ($LASTEXITCODE -ne 0) { throw 'Symbol server download failed' }
    }
    if (-not (Test-Path -LiteralPath $pdbFull)) {
        throw "PDB missing after download step: $pdbFull"
    }
}

$pyArgs = @('scripts/verify-windows-kernel-layout.py',
    '--llvm', $LLVM, '--output-dir', $OutputDirectory,
    '--wdk-include-dir', $wdkInc, '--base-sdk-include', $BaseSdkInclude,
    '--kernel-pe', $KernelPe, '--kernel-pdb', $pdbFull)
if ($symbolUrl) { $pyArgs += @('--symbol-url', $symbolUrl) }
if ($RequireBuild) { $pyArgs += @('--require-build', $RequireBuild) }

$transcript = [System.Collections.Generic.List[string]]::new()
$savedEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
try {
    & $Python @pyArgs 2>&1 | ForEach-Object { $line = "$_"; $transcript.Add($line); Write-Host $line }
    $code = $LASTEXITCODE
} finally {
    $ErrorActionPreference = $savedEap
}
if ($EvidenceOutputDir) {
    $evFull = [IO.Path]::GetFullPath((Join-Path $root $EvidenceOutputDir))
    New-Item -ItemType Directory -Force -Path $evFull | Out-Null
    Copy-Item -LiteralPath (Join-Path $outFull 'layout-verification.json') `
        -Destination (Join-Path $evFull 'layout-verification.json') -Force
    Copy-Item -LiteralPath (Join-Path $outFull 'layout-verification-summary.md') `
        -Destination (Join-Path $evFull 'layout-verification-summary.md') -Force
    $prov = [ordered]@{
        note = 'Offline/online struct layout verification metadata. No Microsoft PDB or PE bytes are stored in this directory. PDB/headers stay in gitignored build/ caches.'
        wrapper_exit_code = $code
        kernel_pe = $KernelPe
        kernel_pdb = $pdbFull
        symbol_url = $symbolUrl
        wdk_package_version = $WdkPackageVersion
        wdk_nupkg_provenance_file = "$wdkNupkg"
        require_build = $RequireBuild
    }
    $prov | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $evFull 'provenance.json') -Encoding utf8
    $transcript | Set-Content -LiteralPath (Join-Path $evFull 'run.log') -Encoding utf8
}
if ($code -ne 0) { throw "Layout verification failed with exit code $code" }
Write-Output 'Windows kernel layout verification wrapper PASS'
