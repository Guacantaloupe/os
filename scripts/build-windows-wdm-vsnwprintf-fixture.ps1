param(
    [string]$OutputDirectory = 'build/windows-wdm-vsnwprintf-fixture',
    [string]$Compiler = 'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe',
    [string]$Linker = 'C:\Program Files\LLVM\bin\lld-link.exe',
    [string]$DllTool = 'C:\Program Files\LLVM\bin\llvm-dlltool.exe'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$source = 'tests/fixtures/windows_wdm_vsnwprintf_driver.c'
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $output | Out-Null
foreach ($required in @($source, $Compiler, $Linker, $DllTool)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing fixture input: $required" }
}

$defPath = Join-Path $output 'ntoskrnl-vsnw.def'
$libPath = Join-Path $output 'ntoskrnl-vsnw.lib'
[IO.File]::WriteAllText($defPath,
    "LIBRARY ntoskrnl.exe`nEXPORTS`n  _vsnwprintf`n  IoCreateDevice`n  IoDeleteDevice`n  IofCompleteRequest`n",
    [Text.Encoding]::ASCII)

$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add("source: $source")
$savedEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $DllTool -m i386:x86-64 -d $defPath -l $libPath 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $libPath)) { throw 'llvm-dlltool failed' }

$obj = Join-Path $output 'wdm_vsnw.o'
$img = Join-Path $output 'wdm_vsnw.sys'
$compile = @('-c', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
    '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-mno-stack-arg-probe',
    '-mno-sse', '-mno-sse2', '-mno-mmx', '-mno-avx', $source, '-o', $obj)
$link = @('/nologo', '/entry:DriverEntry', '/subsystem:native', '/nodefaultlib',
    '/machine:x64', '/base:0x140000000', '/dynamicbase', '/timestamp:0',
    '/lldmingw', "/out:$img", $obj, $libPath)
$co = @(& $Compiler @compile 2>&1)
$compileRc = $LASTEXITCODE
if ($compileRc -ne 0) {
    $lines.Add(($co | Out-String).TrimEnd())
    $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
    throw "compile failed: $($co | Out-String)"
}
$lo = @(& $Linker @link 2>&1)
$linkRc = $LASTEXITCODE
$lines.Add(($lo | Out-String).TrimEnd())
if ($linkRc -ne 0) {
    $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
    throw "link failed: $($lo | Out-String)"
}
$audit = @(& python 'scripts/audit-windows-driver-imports.py' $img '--profile' 'nt_io_device_10_0_26100_9974' 2>&1)
$auditText = ($audit | Out-String).TrimEnd()
$lines.Add("variant wdm_vsnw audit: $auditText")
$sha = (Get-FileHash -LiteralPath $img -Algorithm SHA256).Hash.ToLowerInvariant()
$lines.Add("variant wdm_vsnw sha256: $sha")
$lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
if ($auditText -notmatch '0 unsupported' -or
    $auditText -notmatch 'OK\s+ntoskrnl\.exe!_vsnwprintf:' -or
    $auditText -notmatch '\d+ imports; \d+ registered;') {
    throw "import audit failed: $auditText"
}
$ErrorActionPreference = $savedEap
Write-Output "Built wdm_vsnw: SHA-256 $sha"
