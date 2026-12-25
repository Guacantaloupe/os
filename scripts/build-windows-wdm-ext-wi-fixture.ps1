param(
    [string]$OutputDirectory = 'build/windows-wdm-ext-wi-fixture',
    [string]$Compiler = 'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe',
    [string]$Linker = 'C:\Program Files\LLVM\bin\lld-link.exe',
    [string]$DllTool = 'C:\Program Files\LLVM\bin\llvm-dlltool.exe'
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$source = 'tests/fixtures/windows_wdm_ext_work_item_driver.c'
$output = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $output | Out-Null
foreach ($required in @($source, $Compiler, $Linker, $DllTool)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing fixture input: $required" }
}

$defPath = Join-Path $output 'ntoskrnl-extwi.def'
$libPath = Join-Path $output 'ntoskrnl-extwi.lib'
[IO.File]::WriteAllText($defPath,
    "LIBRARY ntoskrnl.exe`nEXPORTS`n  IoQueueWorkItemEx`n  IoQueueWorkItem`n  ExQueueWorkItem`n  IoAllocateWorkItem`n  IoFreeWorkItem`n  IoInitializeWorkItem`n  IoUninitializeWorkItem`n  ExAllocatePool2`n  ExFreePool`n  IoCreateDevice`n  IoDeleteDevice`n  IofCompleteRequest`n  KeGetCurrentIrql`n",
    [Text.Encoding]::ASCII)

$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add("source: $source")
$savedEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
& $DllTool -m i386:x86-64 -d $defPath -l $libPath 2>&1 | Out-Null
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $libPath)) { throw 'llvm-dlltool failed' }

$variants = @(
    @{ Name = 'wdm_extwi'; Flag = '' },
    @{ Name = 'wdm_extwi_neg1'; Flag = '-DEXT_NEG_MODE=1' },
    @{ Name = 'wdm_extwi_neg2'; Flag = '-DEXT_NEG_MODE=2' },
    @{ Name = 'wdm_extwi_neg3'; Flag = '-DEXT_NEG_MODE=3' },
    @{ Name = 'wdm_extwi_neg4'; Flag = '-DEXT_NEG_MODE=4' },
    @{ Name = 'wdm_extwi_neg5'; Flag = '-DEXT_NEG_MODE=5' },
    @{ Name = 'wdm_extwi_neg6'; Flag = '-DEXT_NEG_MODE=6' },
    @{ Name = 'wdm_extwi_neg7'; Flag = '-DEXT_NEG_MODE=7' },
    @{ Name = 'wdm_extwi_neg8'; Flag = '-DEXT_NEG_MODE=8' },
    @{ Name = 'wdm_extwi_neg9'; Flag = '-DEXT_NEG_MODE=9' },
    @{ Name = 'wdm_extwi_neg10'; Flag = '-DEXT_NEG_MODE=10' }
)
foreach ($v in $variants) {
    $obj = Join-Path $output "$($v.Name).o"
    $img = Join-Path $output "$($v.Name).sys"
    $compile = @('-c', '-O2', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
        '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-mno-stack-arg-probe',
        '-mno-sse', '-mno-sse2', '-mno-mmx', '-mno-avx')
    if ($v.Flag) { $compile += $v.Flag }
    $compile += @($source, '-o', $obj)
    $link = @('/nologo', '/entry:DriverEntry', '/subsystem:native', '/nodefaultlib',
        '/machine:x64', '/base:0x140000000', '/dynamicbase', '/timestamp:0',
        '/lldmingw', "/out:$img", $obj, $libPath)
    $co = @(& $Compiler @compile 2>&1)
    $compileRc = $LASTEXITCODE
    if ($compileRc -ne 0) {
        $lines.Add(($co | Out-String).TrimEnd())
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
    $lines.Add("variant $($v.Name) audit: $auditText")
    $sha = (Get-FileHash -LiteralPath $img -Algorithm SHA256).Hash.ToLowerInvariant()
    $lines.Add("variant $($v.Name) sha256: $sha")
    $commonOk = ($auditText -match '0 unsupported') -and ($auditText -match '\d+ imports; \d+ registered;')
    $posOk = $true
    if ($v.Name -eq 'wdm_extwi') {
        $posOk = ($auditText -match 'OK\s+ntoskrnl\.exe!IoQueueWorkItemEx:') -and
                 ($auditText -match 'OK\s+ntoskrnl\.exe!ExQueueWorkItem:')
    }
    if (-not $commonOk -or -not $posOk) {
        $lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
        throw "import audit failed for $($v.Name): $auditText"
    }
    Write-Output "Built $($v.Name): SHA-256 $sha"
}
$ErrorActionPreference = $savedEap
$lines | Set-Content (Join-Path $output 'build.log') -Encoding utf8
