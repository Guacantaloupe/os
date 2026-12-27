param(
    [string]$OutputDirectory = 'build/windows-wdm-crit-fixture',
    [string]$Compiler = 'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe',
    [string]$Objdump = 'C:\mingw64\bin\objdump.exe',
    [string]$Linker = 'C:\Program Files\LLVM\bin\lld-link.exe',
    [string]$DllTool = 'C:\Program Files\LLVM\bin\llvm-dlltool.exe'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$source = 'tests/fixtures/windows_wdm_crit_driver.c'
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $output | Out-Null
foreach ($required in @($source, $Compiler, $Objdump, $Linker, $DllTool)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing fixture input: $required" }
}

$defPath = Join-Path $output 'ntoskrnl-crit.def'
$libPath = Join-Path $output 'ntoskrnl-crit.lib'
[IO.File]::WriteAllText($defPath,
    "LIBRARY ntoskrnl.exe`nEXPORTS`n  KeEnterCriticalRegion`n  KeLeaveCriticalRegion`n  KeGetCurrentIrql`n  IoCreateDevice`n  IoDeleteDevice`n  IofCompleteRequest`n",
    [Text.Encoding]::ASCII)

$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add("source: $source")
$savedEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $DllTool -m i386:x86-64 -d $defPath -l $libPath 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $libPath)) { throw 'llvm-dlltool failed' }

foreach ($v in @(
    @{ Name = 'wdm_crit'; Defines = @(); Exp = 6 },
    @{ Name = 'wdm_crit_unbalanced'; Defines = @('-DCRIT_UNBALANCED_LEAVE=1'); Exp = 5 }
)) {
    $obj = Join-Path $output "$($v.Name).o"
    $img = Join-Path $output "$($v.Name).sys"
    $compile = @('-c', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
        '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-mno-stack-arg-probe',
        '-mno-sse', '-mno-sse2', '-mno-mmx', '-mno-avx') + $v.Defines + @($source, '-o', $obj)
    $link = @('/nologo', '/entry:DriverEntry', '/subsystem:native', '/nodefaultlib',
        '/machine:x64', '/base:0x140000000', '/dynamicbase', '/timestamp:0',
        '/lldmingw', "/out:$img", $obj, $libPath)
    $co = @(& $Compiler @compile 2>&1)
    $compileRc = $LASTEXITCODE
    $lines.Add(($co | Out-String).TrimEnd())
    if ($compileRc -ne 0) {
        $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
        throw "compile failed for $($v.Name): $($co | Out-String)"
    }
    $lo = @(& $Linker @link 2>&1)
    $linkRc = $LASTEXITCODE
    $lines.Add(($lo | Out-String).TrimEnd())
    if ($linkRc -ne 0) {
        $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
        throw "link failed for $($v.Name): $($lo | Out-String)"
    }
    $audit = @(& python 'scripts/audit-windows-driver-imports.py' $img '--profile' 'nt_io_device_10_0_26100_9974' 2>&1)
    $auditText = ($audit | Out-String).TrimEnd()
    $lines.Add("variant $($v.Name) import audit: $auditText")
    $sha = (Get-FileHash -LiteralPath $img -Algorithm SHA256).Hash.ToLowerInvariant()
    $lines.Add("variant $($v.Name) sha256: $sha")
    $expText = "$($v.Exp) imports; $($v.Exp) registered; 0 unsupported"
    if ($auditText -notmatch [regex]::Escape($expText) -or
        $auditText -notmatch 'OK\s+ntoskrnl\.exe!KeLeaveCriticalRegion:') {
        $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
        throw "import audit failed for $($v.Name): $auditText"
    }
    Write-Output "Built $($v.Name): SHA-256 $sha ($expText)"
}
$ErrorActionPreference = $savedEap
$lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
