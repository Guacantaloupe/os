param(
    [string]$OutputDirectory = 'build/windows-exe-corpus',
    [string]$ExportDir = '',
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$Python = 'python'
)

# Cross-compile and statically verify the Wine+WoW64 .exe behavior corpus.
# Does NOT execute any .exe on the host and does NOT claim OS runtime evidence.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$argsList = @('scripts/build-windows-exe-corpus.py', '--llvm', $LLVM, '--output-dir', $OutputDirectory)
if ($ExportDir) { $argsList += @('--export-dir', $ExportDir) }
& $Python @argsList
if ($LASTEXITCODE -ne 0) { throw "EXE corpus static build/validation failed: $LASTEXITCODE" }
Write-Output 'Windows .exe behavior corpus static build check PASS (not OS runtime evidence)'
