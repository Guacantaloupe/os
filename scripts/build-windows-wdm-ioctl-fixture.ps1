param(
    [string]$OutputDirectory = 'build/windows-wdm-ioctl-fixture',
    [string]$DDKInclude = $(if ($env:WINDOWS_DDK_INCLUDE) {
        $env:WINDOWS_DDK_INCLUDE
    } else {
        'C:\mingw64\x86_64-w64-mingw32\include\ddk'
    }),
    [string]$Compiler = $(if ($env:WINDOWS_DRIVER_CC) {
        $env:WINDOWS_DRIVER_CC
    } else {
        'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe'
    }),
    [string]$Objdump = 'C:\mingw64\bin\objdump.exe',
    [string]$Linker = $(if ($env:LLVM) {
        Join-Path $env:LLVM 'lld-link.exe'
    } else {
        'C:\Program Files\LLVM\bin\lld-link.exe'
    }),
    [string]$NtoskrnlImportLibrary = 'C:\mingw64\x86_64-w64-mingw32\lib\libntoskrnl.a'
)

# Build the OS Windows-compatibility WDM test fixture as a genuine
# PE32+ AMD64 Native-subsystem image using the MinGW-w64 DDK headers and
# that toolchain's ntoskrnl import library. This is host build tooling; the
# produced image is executed only by the Ring 3 DBT runner, never by the host
# Windows kernel.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$source = 'tests/fixtures/windows_wdm_ioctl_driver.c'
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
$object = Join-Path $output 'wdm_ioctl_driver.o'
$image = Join-Path $output 'wdm_ioctl.sys'
$log = Join-Path $output 'build.log'
foreach ($required in @($source, $DDKInclude, $Compiler, $Objdump,
                        $Linker, $NtoskrnlImportLibrary)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required Windows WDM fixture build input is missing: $required"
    }
}
New-Item -ItemType Directory -Force -Path $output | Out-Null

$compile = @(
    '-c', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
    '-fno-tree-vectorize', '-mno-stack-arg-probe',
    '-D_AMD64_', '-DWIN64', '-D_WIN32_WINNT=0x0A00',
    "-I$DDKInclude", $source, '-o', $object
)
# LLD's COFF linker emits a minimal, spec-shaped import descriptor table
# (Size = 0x28 including the terminating descriptor). GNU ld names the
# directory size as the whole .idata section, which the strict PE loader
# validation rejects.
$link = @(
    '/nologo', '/entry:DriverEntry', '/subsystem:native', '/nodefaultlib',
    '/machine:x64', '/base:0x140000000', '/dynamicbase', '/timestamp:0',
    '/lldmingw', "/out:$image", $object, $NtoskrnlImportLibrary
)
$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add("# Windows WDM fixture build")
$lines.Add("source: $source")
$lines.Add("ddk include: $DDKInclude")
$lines.Add("compiler: $Compiler")
$lines.Add("linker: $Linker")
$lines.Add("ntoskrnl import library: $NtoskrnlImportLibrary")
$lines.Add("image: $image")
$lines.Add("")
$lines.Add("compile: $Compiler $($compile -join ' ')")
$compileOutput = @(& $Compiler @compile 2>&1)
$lines.Add(($compileOutput | Out-String).TrimEnd())
if ($LASTEXITCODE -ne 0) {
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    throw "Windows WDM fixture compilation failed: $LASTEXITCODE"
}
$lines.Add("")
$lines.Add("link: $Linker $($link -join ' ')")
$linkOutput = @(& $Linker @link 2>&1)
$lines.Add(($linkOutput | Out-String).TrimEnd())
if ($LASTEXITCODE -ne 0) {
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    throw "Windows WDM fixture link failed: $LASTEXITCODE"
}
if (-not (Test-Path -LiteralPath $image)) {
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    throw "Windows WDM fixture image was not produced"
}

$headers = @(& $Objdump -p $image 2>&1)
$headersText = ($headers | Out-String)
$lines.Add("")
$lines.Add("image headers:")
$lines.Add($headersText.TrimEnd())
if ($LASTEXITCODE -ne 0) {
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    throw "Windows WDM fixture PE inspection failed: $LASTEXITCODE"
}
if ($headersText -notmatch 'Magic\s+020b\s+\(PE32\+\)' -or
    $headersText -notmatch 'Subsystem\s+00000001\s+\(NT native\)') {
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    throw 'Windows WDM fixture is not a PE32+ AMD64 Native-subsystem image'
}
foreach ($name in @('IoCreateDevice', 'IoDeleteDevice', 'IofCompleteRequest')) {
    if ($headersText -notmatch [regex]::Escape($name)) {
        $lines | Set-Content -LiteralPath $log -Encoding utf8
        throw "Windows WDM fixture is missing expected import: $name"
    }
}

$auditOutput = @(& python 'scripts/audit-windows-driver-imports.py' $image `
    '--profile' 'nt_io_device_10_0_26100_9974' 2>&1)
$lines.Add("")
$lines.Add("import audit:")
$lines.Add(($auditOutput | Out-String).TrimEnd())
$lines | Set-Content -LiteralPath $log -Encoding utf8
if ($LASTEXITCODE -ne 0) {
    throw "Windows WDM fixture import audit failed: $LASTEXITCODE"
}
$auditText = ($auditOutput | Out-String)
if ($auditText -notmatch '3 imports; 3 registered; 0 unsupported') {
    throw "Windows WDM fixture import audit did not resolve all three imports: $auditText"
}
Write-Output "Built Windows WDM PE32+ Native fixture: $image"
Write-Output "Build log: $log"
