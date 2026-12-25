param(
    [string]$OutputDirectory = 'build/windows-wdm-etw-fixture',
    [string]$Compiler = 'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe',
    [string]$Objdump = 'C:\mingw64\bin\objdump.exe',
    [string]$Linker = 'C:\Program Files\LLVM\bin\lld-link.exe',
    [string]$DllTool = 'C:\Program Files\LLVM\bin\llvm-dlltool.exe'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$source = 'tests/fixtures/windows_wdm_etw_driver.c'
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $output | Out-Null
foreach ($required in @($source, $Compiler, $Objdump, $Linker, $DllTool)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing fixture input: $required" }
}

# Generate a minimal import-only ntoskrnl.exe library because the host MinGW
# libntoskrnl.a predates EtwSetInformation. Pure build-time input; never run.
$defPath = Join-Path $output 'ntoskrnl-etw.def'
$libPath = Join-Path $output 'ntoskrnl-etw.lib'
[IO.File]::WriteAllText($defPath,
    "LIBRARY ntoskrnl.exe`nEXPORTS`n  EtwRegister`n  EtwUnregister`n  EtwWriteTransfer`n  EtwSetInformation`n",
    [Text.Encoding]::ASCII)

$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add("source: $source")
$lines.Add("compiler: $Compiler")
$lines.Add("linker: $Linker")
$lines.Add("dlltool: $DllTool")
$savedEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$lines.Add("compiler version: $(((& $Compiler --version) -join ' | ').TrimEnd(' ', '|'))")
$lines.Add("linker version: $(((& $Linker --version) -join ' | ').TrimEnd(' ', '|'))")
& $DllTool -m i386:x86-64 -d $defPath -l $libPath 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $libPath)) { throw 'llvm-dlltool import library build failed' }

$obj = Join-Path $output 'wdm_etw.o'
$img = Join-Path $output 'wdm_etw.sys'
$compile = @('-c', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-mno-stack-arg-probe',
    '-mno-sse', '-mno-sse2', '-mno-mmx', '-mno-avx', $source, '-o', $obj)
$link = @('/nologo', '/entry:DriverEntry', '/subsystem:native', '/nodefaultlib',
    '/machine:x64', '/base:0x140000000', '/dynamicbase', '/timestamp:0',
    '/lldmingw', "/out:$img", $obj, $libPath)

$lines.Add("compile: $Compiler $($compile -join ' ')")
$co = @(& $Compiler @compile 2>&1)
$compileRc = $LASTEXITCODE
$lines.Add(($co | Out-String).TrimEnd())
if ($compileRc -ne 0) {
    $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
    throw "compile failed: $($co | Out-String)"
}
$lines.Add("link: $Linker $($link -join ' ')")
$lo = @(& $Linker @link 2>&1)
$linkRc = $LASTEXITCODE
$ErrorActionPreference = $savedEap
$lines.Add(($lo | Out-String).TrimEnd())
if ($linkRc -ne 0) {
    $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
    throw "link failed: $($lo | Out-String)"
}
$ht = ((& $Objdump -p $img 2>&1) | Out-String)
if ($ht -notmatch 'Magic\s+020b\s+\(PE32\+\)' -or $ht -notmatch 'Subsystem\s+00000001\s+\(NT native\)') {
    $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
    throw 'wdm_etw not PE32+ Native'
}
$audit = @(& python 'scripts/audit-windows-driver-imports.py' $img '--profile' 'nt_io_device_10_0_26100_9974' 2>&1)
$auditText = ($audit | Out-String).TrimEnd()
$lines.Add("import audit:")
$lines.Add($auditText)
$sha = (Get-FileHash -LiteralPath $img -Algorithm SHA256).Hash.ToLowerInvariant()
$lines.Add("sha256: $sha")
$lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
if ($auditText -notmatch '4 imports; 4 registered; 0 unsupported') {
    throw "import audit failed: $auditText"
}
Write-Output "Built wdm_etw: SHA-256 $sha (4 imports; 4 registered; 0 unsupported)"
