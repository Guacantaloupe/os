$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$sourceRoot = 'third_party/windows-driver-reimpl/src'
$ddk = if ($env:WINDOWS_DDK_INCLUDE) {
    $env:WINDOWS_DDK_INCLUDE
} else {
    'C:\mingw64\x86_64-w64-mingw32\include\ddk'
}
$compiler = if ($env:WINDOWS_DRIVER_CC) { $env:WINDOWS_DRIVER_CC } else { 'gcc' }
$outputRoot = 'build/windows-driver-reimpl'

if (-not (Test-Path -LiteralPath $sourceRoot)) {
    throw "Windows driver reimplementation sources are missing: $sourceRoot"
}
if (-not (Test-Path -LiteralPath $ddk)) {
    throw "MinGW DDK headers are missing: $ddk"
}
if (-not (Get-Command $compiler -ErrorAction SilentlyContinue)) {
    throw "Windows driver C compiler was not found: $compiler"
}

New-Item -ItemType Directory -Force -Path $outputRoot | Out-Null
$sources = @(Get-ChildItem -LiteralPath $sourceRoot -Recurse -File -Filter '*.c' |
    Sort-Object FullName)
$expectedObjects = [System.Collections.Generic.HashSet[string]]::new(
    [System.StringComparer]::OrdinalIgnoreCase)
foreach ($source in $sources) {
    $relative = $source.FullName.Substring((Resolve-Path $sourceRoot).Path.Length + 1)
    $objectName = [IO.Path]::ChangeExtension($relative, '.o') -replace '[\/]', '_'
    [void]$expectedObjects.Add($objectName)
}
foreach ($object in Get-ChildItem -LiteralPath $outputRoot -File -Filter '*.o') {
    if (-not $expectedObjects.Contains($object.Name)) {
        Remove-Item -LiteralPath $object.FullName -Force
    }
}
$failed = [System.Collections.Generic.List[string]]::new()
$warningCount = 0

foreach ($source in $sources) {
    $relative = $source.FullName.Substring((Resolve-Path $sourceRoot).Path.Length + 1)
    $objectName = [IO.Path]::ChangeExtension($relative, '.o') -replace '[\\/]', '_'
    $object = Join-Path $outputRoot $objectName
    $arguments = @(
        '-c', '-O2', '-Wall', '-Wextra', '-ffreestanding',
        '-fno-stack-protector', '-D_AMD64_', '-DWIN64', "-I$ddk",
        $source.FullName, '-o', $object
    )
    $output = @(& $compiler @arguments 2>&1)
    if ($LASTEXITCODE -ne 0) {
        $failed.Add($relative)
        Write-Host "FAIL $relative" -ForegroundColor Red
        $output | ForEach-Object { Write-Host $_ }
        continue
    }
    $warnings = @($output | Where-Object { $_.ToString() -match 'warning:' })
    $warningCount += $warnings.Count
}

Write-Host ("sources: {0}, failed: {1}, warnings: {2}" -f `
    $sources.Count, $failed.Count, $warningCount)
Write-Host "COFF objects: $outputRoot"
Write-Host 'This target only compiles objects; it does not link or load NT drivers.'
if ($failed.Count -gt 0) {
    Write-Host ('Failed sources: ' + ($failed -join ', ')) -ForegroundColor Red
    exit 1
}
exit 0
