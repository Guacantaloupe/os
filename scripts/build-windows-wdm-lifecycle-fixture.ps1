param(
    [string]$OutputDirectory = 'build/windows-wdm-lifecycle-fixture',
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

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$source = 'tests/fixtures/windows_wdm_lifecycle_driver.c'
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
$object = Join-Path $output 'wdm_lifecycle_driver.o'
$image = Join-Path $output 'wdm_lifecycle.sys'
$log = Join-Path $output 'build.log'
foreach ($required in @($source, $DDKInclude, $Compiler, $Objdump,
                        $Linker, $NtoskrnlImportLibrary)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required WDM lifecycle fixture input is missing: $required"
    }
}
New-Item -ItemType Directory -Force -Path $output | Out-Null

$compile = @(
    '-c', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
    '-mno-stack-arg-probe', '-D_AMD64_', '-DWIN64', '-D_WIN32_WINNT=0x0A00',
    "-I$DDKInclude", $source, '-o', $object
)
$link = @(
    '/nologo', '/entry:DriverEntry', '/subsystem:native', '/nodefaultlib',
    '/machine:x64', '/base:0x140000000', '/dynamicbase', '/timestamp:0',
    '/lldmingw', "/out:$image", $object, $NtoskrnlImportLibrary
)
$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add('# Windows WDM lifecycle fixture build (host toolchain only)')
$lines.Add("source: $source")
$lines.Add("ddk include: $DDKInclude")
$lines.Add("compiler: $Compiler")
$lines.Add("linker: $Linker")
$lines.Add("ntoskrnl import library: $NtoskrnlImportLibrary")
$savedEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$compilerVersion = ((& $Compiler --version) -join ' | ').TrimEnd(' ', '|')
$linkerVersion = ((& $Linker --version) -join ' | ').TrimEnd(' ', '|')
$ErrorActionPreference = $savedEap
$lines.Add("compiler version: $compilerVersion")
$lines.Add("linker version: $linkerVersion")
$lines.Add("")
$lines.Add("compile: $Compiler $($compile -join ' ')")
$compileOutput = @(& $Compiler @compile 2>&1)
$lines.Add(($compileOutput | Out-String).TrimEnd())
if ($LASTEXITCODE -ne 0) {
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    throw "WDM lifecycle fixture compilation failed: $LASTEXITCODE"
}
$lines.Add("")
$lines.Add("link: $Linker $($link -join ' ')")
$linkOutput = @(& $Linker @link 2>&1)
$lines.Add(($linkOutput | Out-String).TrimEnd())
if ($LASTEXITCODE -ne 0) {
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    throw "WDM lifecycle fixture link failed: $LASTEXITCODE"
}

$headers = @(& $Objdump -p $image 2>&1)
$headersText = ($headers | Out-String)
$lines.Add("")
$lines.Add('image headers:')
$lines.Add($headersText.TrimEnd())
if ($LASTEXITCODE -ne 0 -or
    $headersText -notmatch 'Magic\s+020b\s+\(PE32\+\)' -or
    $headersText -notmatch 'Subsystem\s+00000001\s+\(NT native\)') {
    $lines | Set-Content -LiteralPath $log -Encoding utf8
    throw 'WDM lifecycle fixture is not a PE32+ Native image'
}
foreach ($name in @('IoCreateDevice', 'IoDeleteDevice', 'IofCompleteRequest')) {
    if ($headersText -notmatch [regex]::Escape($name)) {
        $lines | Set-Content -LiteralPath $log -Encoding utf8
        throw "WDM lifecycle fixture is missing import: $name"
    }
}
$auditOutput = @(& python 'scripts/audit-windows-driver-imports.py' $image `
    '--profile' 'nt_io_device_10_0_26100_9974' 2>&1)
$lines.Add('')
$lines.Add('import audit:')
$lines.Add(($auditOutput | Out-String).TrimEnd())
$sha256 = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash.ToLowerInvariant()
$lines.Add('')
$lines.Add("sha256: $sha256")
$lines | Set-Content -LiteralPath $log -Encoding utf8
if ($LASTEXITCODE -ne 0 -or
    ($auditOutput -join "`n") -notmatch '3 imports; 3 registered; 0 unsupported') {
    throw "WDM lifecycle fixture import audit failed: $($auditOutput -join ' ')"
}
Write-Output "Built Windows WDM PE32+ Native lifecycle fixture: $image"
Write-Output "SHA-256: $sha256"
Write-Output "Build log: $log"
