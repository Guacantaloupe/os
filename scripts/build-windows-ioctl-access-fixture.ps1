param(
    [string]$OutputDirectory = 'build/windows-ioctl-access-fixture',
    [string]$DDKInclude = $(if ($env:WINDOWS_DDK_INCLUDE) { $env:WINDOWS_DDK_INCLUDE } else { 'C:\mingw64\x86_64-w64-mingw32\include\ddk' }),
    [string]$Compiler = $(if ($env:WINDOWS_DRIVER_CC) { $env:WINDOWS_DRIVER_CC } else { 'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe' }),
    [string]$Objdump = 'C:\mingw64\bin\objdump.exe',
    [string]$Linker = $(if ($env:LLVM) { Join-Path $env:LLVM 'lld-link.exe' } else { 'C:\Program Files\LLVM\bin\lld-link.exe' }),
    [string]$NtoskrnlImportLibrary = 'C:\mingw64\x86_64-w64-mingw32\lib\libntoskrnl.a'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$source = 'tests/fixtures/windows_ioctl_access_driver.c'
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
$object = Join-Path $output 'ioctl_access_driver.o'
$image = Join-Path $output 'ioctl_access.sys'
$log = Join-Path $output 'build.log'
foreach ($required in @($source, $DDKInclude, $Compiler, $Objdump, $Linker, $NtoskrnlImportLibrary)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing fixture input: $required" }
}
New-Item -ItemType Directory -Force -Path $output | Out-Null

$compile = @('-c', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-mno-stack-arg-probe',
    '-D_AMD64_', '-DWIN64', '-D_WIN32_WINNT=0x0A00', "-I$DDKInclude", $source, '-o', $object)
$link = @('/nologo', '/entry:DriverEntry', '/subsystem:native', '/nodefaultlib',
    '/machine:x64', '/base:0x140000000', '/dynamicbase', '/timestamp:0',
    '/lldmingw', "/out:$image", $object, $NtoskrnlImportLibrary)
$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add("source: $source")
$lines.Add("ddk include: $DDKInclude")
$lines.Add("compiler: $Compiler")
$lines.Add("linker: $Linker")
$saved = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$cv = ((& $Compiler --version) -join ' | ').TrimEnd(' ', '|')
$lv = ((& $Linker --version) -join ' | ').TrimEnd(' ', '|')
$ErrorActionPreference = $saved
$lines.Add("compiler version: $cv")
$lines.Add("linker version: $lv")
$lines.Add("compile: $Compiler $($compile -join ' ')")
$co = @(& $Compiler @compile 2>&1)
$lines.Add(($co | Out-String).TrimEnd())
if ($LASTEXITCODE -ne 0) { $lines | Set-Content $log -Encoding utf8; throw "fixture compile failed: $LASTEXITCODE" }
$lines.Add("link: $Linker $($link -join ' ')")
$lo = @(& $Linker @link 2>&1)
$lines.Add(($lo | Out-String).TrimEnd())
if ($LASTEXITCODE -ne 0) { $lines | Set-Content $log -Encoding utf8; throw "fixture link failed: $LASTEXITCODE" }

$ht = ((& $Objdump -p $image 2>&1) | Out-String)
$lines.Add('image headers:')
$lines.Add($ht.TrimEnd())
if ($ht -notmatch 'Magic\s+020b\s+\(PE32\+\)' -or $ht -notmatch 'Subsystem\s+00000001\s+\(NT native\)') {
    $lines | Set-Content $log -Encoding utf8
    throw 'fixture not PE32+ Native'
}
$audit = @(& python 'scripts/audit-windows-driver-imports.py' $image '--profile' 'nt_io_device_10_0_26100_9974' 2>&1)
$lines.Add('import audit:')
$lines.Add(($audit | Out-String).TrimEnd())
$sha = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash.ToLowerInvariant()
$lines.Add("sha256: $sha")
$lines | Set-Content $log -Encoding utf8
if ($LASTEXITCODE -ne 0 -or ($audit -join "`n") -notmatch '3 imports; 3 registered; 0 unsupported') {
    throw "fixture import audit failed: $($audit -join ' ')"
}
Write-Output "Built IOCTL access fixture: $image"
Write-Output "SHA-256: $sha"
