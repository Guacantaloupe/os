param(
    [string]$Output = 'build/ext4-journal-demo.img',
    [string]$ExecChild,
    [ValidateRange(2, 1024)]
    [int]$SizeMiB = 2
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$buildDir = 'build/lwext4-journal-image'
cmake -S 'scripts/lwext4-journal-image' -B $buildDir -G Ninja `
    '-DCMAKE_POLICY_VERSION_MINIMUM=3.5'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $buildDir --target lwext4-journal-image
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if ($ExecChild) {
    if (-not (Test-Path -LiteralPath $ExecChild -PathType Leaf)) {
        throw "exec child ELF not found: $ExecChild"
    }
    & (Join-Path $buildDir 'lwext4-journal-image.exe') $Output $ExecChild `
        --size-mib $SizeMiB
} else {
    & (Join-Path $buildDir 'lwext4-journal-image.exe') $Output `
        --size-mib $SizeMiB
}
if ($LASTEXITCODE) { exit $LASTEXITCODE }
