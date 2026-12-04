param(
    [ValidateSet('x86_64', 'aarch64')]
    [string]$Architecture = 'x86_64'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$source = 'third_party/libffi-3.8.2'
$bash = 'C:\msys64\usr\bin\bash.exe'
$clang = 'C:\msys64\clang64\bin\clang.exe'
$target = if ($Architecture -eq 'aarch64') {
    'aarch64-unknown-linux-gnu'
} else {
    'x86_64-unknown-linux-gnu'
}
$mlibcStage = "build/mlibc-$Architecture-shared-stage"
$build = "build/libffi-$Architecture"
$stage = "build/libffi-$Architecture-stage"

foreach ($required in @($source, $bash, $clang,
                        "$mlibcStage/include/stdio.h",
                        "$mlibcStage/lib/libc.so")) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required libffi build input is missing: $required"
    }
}

function ConvertTo-BashPath([string]$Path) {
    $converted = (& $bash -lc "cygpath -u '$Path'").Trim()
    if ($LASTEXITCODE -ne 0 -or -not $converted) {
        throw "Could not convert path for the MSYS build tools: $Path"
    }
    return $converted
}

$resourceDir = (& $clang '-print-resource-dir').Trim()
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$sourceBash = ConvertTo-BashPath (Resolve-Path $source).Path
$buildBash = ConvertTo-BashPath ([IO.Path]::GetFullPath($build))
$stageBash = ConvertTo-BashPath ([IO.Path]::GetFullPath($stage))
$mlibcBash = ConvertTo-BashPath ([IO.Path]::GetFullPath($mlibcStage))
$resourceBash = ConvertTo-BashPath $resourceDir

New-Item -ItemType Directory -Force -Path $build, $stage | Out-Null
$env:CC = "/c/msys64/clang64/bin/clang.exe --target=$target"
$env:CFLAGS = "-O2 -fPIC -nostdinc -isystem $resourceBash/include -isystem $mlibcBash/include"
$env:LDFLAGS = "-fuse-ld=lld -nostdlib -Wl,-e,main -L$mlibcBash/lib"
$env:LIBS = '-lc -lm'

$configure = @(
    "cd '$buildBash' && '$sourceBash/configure'",
    '--build=x86_64-pc-msys',
    "--host=$target",
    '--prefix=/usr',
    '--disable-shared',
    '--enable-static',
    '--disable-docs',
    '--disable-exec-static-tramp'
) -join ' '
& $bash -lc $configure
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $bash -lc "cd '$buildBash' && make -j4"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $bash -lc "cd '$buildBash' && make install DESTDIR='$stageBash'"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$archive = Join-Path $stage 'usr/lib/libffi.a'
$header = Join-Path $stage 'usr/include/ffi.h'
$targetHeader = Join-Path $stage 'usr/include/ffitarget.h'
foreach ($artifact in @($archive, $header, $targetHeader)) {
    if (-not (Test-Path -LiteralPath $artifact -PathType Leaf)) {
        throw "Expected libffi target artifact is missing: $artifact"
    }
}

Write-Output "Built libffi 3.8.2 static library for ${Architecture}: $archive"
