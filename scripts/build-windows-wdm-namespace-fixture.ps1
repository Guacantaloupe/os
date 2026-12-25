param(
    [string]$OutputDirectory = 'build/windows-wdm-namespace-fixture',
    [string]$DDKInclude = 'C:\mingw64\x86_64-w64-mingw32\include\ddk',
    [string]$Compiler = 'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe',
    [string]$Objdump = 'C:\mingw64\bin\objdump.exe',
    [string]$Linker = 'C:\Program Files\LLVM\bin\lld-link.exe',
    [string]$NtoskrnlImportLibrary = 'C:\mingw64\x86_64-w64-mingw32\lib\libntoskrnl.a'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$source = 'tests/fixtures/windows_wdm_namespace_driver.c'
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $output | Out-Null
foreach ($required in @($source, $DDKInclude, $Compiler, $Objdump, $Linker, $NtoskrnlImportLibrary)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing fixture input: $required" }
}

$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add("source: $source")
$lines.Add("ddk include: $DDKInclude")
$lines.Add("compiler: $Compiler")
$lines.Add("linker: $Linker")
$saved = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$lines.Add("compiler version: $(((& $Compiler --version) -join ' | ').TrimEnd(' ', '|'))")
$lines.Add("linker version: $(((& $Linker --version) -join ' | ').TrimEnd(' ', '|'))")
$ErrorActionPreference = $saved

foreach ($variant in @(
    @{ Name = 'wdm_ns'; Defines = @() },
    @{ Name = 'wdm_ns_leak'; Defines = @('-DNAME_LEAK_UNLOAD=1') }
)) {
    $obj = Join-Path $output "$($variant.Name).o"
    $img = Join-Path $output "$($variant.Name).sys"
    $compile = @('-c', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
        '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-mno-stack-arg-probe',
        '-D_AMD64_', '-DWIN64', '-D_WIN32_WINNT=0x0A00') + $variant.Defines + @("-I$DDKInclude", $source, '-o', $obj)
    $link = @('/nologo', '/entry:DriverEntry', '/subsystem:native', '/nodefaultlib',
        '/machine:x64', '/base:0x140000000', '/dynamicbase', '/timestamp:0',
        '/lldmingw', "/out:$img", $obj, $NtoskrnlImportLibrary)
    $lines.Add("variant $($variant.Name) compile: $Compiler $($compile -join ' ')")
    $co = @(& $Compiler @compile 2>&1)
    $lines.Add(($co | Out-String).TrimEnd())
    if ($LASTEXITCODE -ne 0) { $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8; throw "compile failed for $($variant.Name)" }
    $lo = @(& $Linker @link 2>&1)
    $lines.Add("variant $($variant.Name) link: $Linker $($link -join ' ')")
    $lines.Add(($lo | Out-String).TrimEnd())
    if ($LASTEXITCODE -ne 0) { $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8; throw "link failed for $($variant.Name)" }
    $ht = ((& $Objdump -p $img 2>&1) | Out-String)
    if ($ht -notmatch 'Magic\s+020b\s+\(PE32\+\)' -or $ht -notmatch 'Subsystem\s+00000001\s+\(NT native\)') {
        $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
        throw "$($variant.Name) not PE32+ Native"
    }
    $audit = @(& python 'scripts/audit-windows-driver-imports.py' $img '--profile' 'nt_io_device_10_0_26100_9974' 2>&1)
    $auditText = ($audit | Out-String).TrimEnd()
    $lines.Add("variant $($variant.Name) import audit:")
    $lines.Add($auditText)
    $sha = (Get-FileHash -LiteralPath $img -Algorithm SHA256).Hash.ToLowerInvariant()
    $lines.Add("variant $($variant.Name) sha256: $sha")
    if ($auditText -notmatch '5 imports; 5 registered; 0 unsupported') {
        $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
        throw "$($variant.Name) import audit failed: $auditText"
    }
    Write-Output "Built $($variant.Name): SHA-256 $sha"
}
$lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
