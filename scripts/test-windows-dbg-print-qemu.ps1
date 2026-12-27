param(
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-dbg-print-qemu',
    [string]$RunnerPackage = 'build/windows-dbg-print-runner',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$KernelImage = '',
    [ValidateRange(60, 900)][int]$WaitSeconds = 150,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [int]$DriverId = 65130,
    [string]$ServiceName = 'KimiWdmDbg',
    [string]$DriverName = 'KimiWdmDbg',
    [string]$ModuleTag = 'driver:windows-dbg-print',
    [switch]$SkipHostPreflight
)

# OS QEMU acceptance of DbgPrintEx slice using an OS-authored fixture with
# IOCTL functional callbacks. Uses stable -KernelImage when supplied.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$controlSource = 'kernel/user/windows_real_driver_control_test.c'
$dataSource = 'kernel/user/windows_dbg_print_client.c'
$clientConfig = 'config/driver-windows-dbg-print-client.json'
$requiredInputs = @($base, $firmwarePath, $linkerScript, $clang, $linker, $Qemu,
    $controlSource, $dataSource, $clientConfig)
if ($KernelImage) { $requiredInputs += $KernelImage } else { $LibraryDirectory = (Resolve-Path -LiteralPath $LibraryDirectory).Path; $requiredInputs += $LibraryDirectory }
foreach ($r in $requiredInputs) {
    if (-not (Test-Path -LiteralPath $r)) { throw "Missing required input: $r" }
}

function Invoke-Logged([string]$name, [scriptblock]$block) {
    $savedEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $block 2>&1 | Tee-Object -Variable captured | Out-Host
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $savedEap }
    if ($code -ne 0) { throw "$name failed with exit code $code" }
}

function Read-Shared([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}

$runRoot = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $runRoot | Out-Null
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $runRoot $label
New-Item -ItemType Directory -Force -Path $run | Out-Null
$esp = Join-Path $run 'esp'
$serialLog = Join-Path $run 'serial.log'
$runLog = Join-Path $run 'run.log'

if ($KernelImage) {
    $kernelSrc = (Resolve-Path -LiteralPath $KernelImage).Path
} else {
    $kernelWork = Join-Path $run 'kernel-build'
    Invoke-Logged 'isolated kernel build' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-x86_64-kernel-isolated.ps1' `
            -OutputDirectory $kernelWork -LibraryDirectory $LibraryDirectory -LLVM $LLVM
    }
    $kernelSrc = Join-Path $kernelWork 'kernel.elf'
}

if (-not $SkipHostPreflight) {
    Invoke-Logged 'DbgPrintEx host preflight' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/test-windows-dbg-print-host.ps1'
    }
}

Invoke-Logged 'fixture build' {
    & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-windows-wdm-dbg-print-fixture.ps1'
}
$fixture = Join-Path $root 'build/windows-wdm-dbg-print-fixture/wdm_dbg.sys'

$packagePath = [IO.Path]::GetFullPath((Join-Path $root $RunnerPackage))
New-Item -ItemType Directory -Force -Path $packagePath | Out-Null
Invoke-Logged 'runner packaging' {
    & python 'scripts/package-windows-driver-compat.py' $fixture `
        '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
        '--service-name' $ServiceName '--driver-id' "$DriverId" `
        '--driver-name' $DriverName '--module-tag' $ModuleTag `
        '--output' (Join-Path $packagePath 'dbg-runner.elf') `
        '--manifest-output' (Join-Path $packagePath 'dbg.manifest')
}
$foundStage = Get-ChildItem -LiteralPath $packagePath -Filter '*.staging.json' | Select-Object -First 1
if (-not $foundStage) { throw 'staging json missing after packager run' }
$staging = Get-Content -LiteralPath $foundStage.FullName -Raw | ConvertFrom-Json

Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
Copy-Item -LiteralPath $kernelSrc -Destination (Join-Path $esp 'kernel.elf') -Force
foreach ($rel in @($staging.runner_file, $staging.manifest_file, $staging.module_image_source)) {
    Copy-Item -LiteralPath (Join-Path $packagePath $rel) -Destination (Join-Path $esp $rel) -Force
}

function Build-Client([string]$src, [string]$obj, [string]$elf, [string]$extraFlag) {
    $flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
        '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mcmodel=small', '-mno-red-zone',
        '-mstackrealign', '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include')
    if ($extraFlag) { $flags += $extraFlag }
    $flags += @('-c', $src, '-o', $obj)
    Invoke-Logged "compile $src" { & $clang @flags }
    Invoke-Logged "link $elf" { & $linker '-T' $linkerScript '-o' $elf $obj }
}

$dObj = Join-Path $run 'dbg-client.o'
$dElf = Join-Path $run 'dbg-client.elf'
$dMan = Join-Path $run 'dbg-client.manifest'
Build-Client $dataSource $dObj $dElf ''
Invoke-Logged 'data client manifest' { & node 'scripts/make-driver-manifest.js' $clientConfig $dMan }
Copy-Item -LiteralPath $dElf -Destination (Join-Path $esp 'dbg-client.elf') -Force
Copy-Item -LiteralPath $dMan -Destination (Join-Path $esp 'dbg-client.manifest') -Force
$cc = Get-Content -LiteralPath $clientConfig -Raw | ConvertFrom-Json

$cObj = Join-Path $run 'dbg-control.o'
$cElf = Join-Path $run 'dbg-control.elf'
Build-Client $controlSource $cObj $cElf "-DTEST_DRIVER_ID=$($DriverId)ULL"
Copy-Item -LiteralPath $cElf -Destination (Join-Path $esp 'dbg-control.elf') -Force

$cfg = Join-Path $esp 'limine.conf'
$tmpl = [regex]::Replace([IO.File]::ReadAllText($cfg),
    '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)', '$1$2')
$dropTags = @('driver:windows-null', 'manifest:driver:windows-null',
    'driver:windows-null-io-test', 'manifest:driver:windows-null-io-test',
    'user:windows-driver-stop-test')
$pairs = [regex]::Matches($tmpl,
    '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
foreach ($pair in $pairs) {
    $t = $pair.Groups[1].Value.Trim()
    if ($t -in $dropTags -or $t.StartsWith('driver-module:0000fde9:')) { $tmpl = $tmpl.Replace($pair.Value, '') }
}
$extra = @(
    "    module_path: boot():/$($staging.runner_file)",
    "    module_string: $($staging.module_tag)",
    "    module_path: boot():/$($staging.manifest_file)",
    "    module_string: $($staging.manifest_tag)",
    "    module_path: boot():/$($staging.module_image_source)",
    "    module_string: $($staging.module_image_tag)",
    '    module_path: boot():/dbg-client.elf',
    "    module_string: $($cc.image_module)",
    '    module_path: boot():/dbg-client.manifest',
    "    module_string: manifest:$($cc.image_module)",
    '    module_path: boot():/dbg-control.elf',
    '    module_string: user:windows-driver-stop-test'
)
$tmplPath = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($tmplPath, $tmpl.TrimEnd() + "`n" + ($extra -join "`n") + "`n", [Text.Encoding]::ASCII)
Invoke-Logged 'limine config' { & node 'scripts/make-limine-config.js' $tmplPath $esp $cfg }

$ev = @(
    "git HEAD: $((git rev-parse HEAD) -join '')",
    "kernel.elf SHA-256: $((Get-FileHash -LiteralPath (Join-Path $esp 'kernel.elf') -Algorithm SHA256).Hash.ToLowerInvariant())",
    "fixture wdm_dbg.sys SHA-256: $((Get-FileHash -LiteralPath $fixture -Algorithm SHA256).Hash.ToLowerInvariant())",
    "runner ELF SHA-256: $((Get-FileHash -LiteralPath (Join-Path $esp $staging.runner_file) -Algorithm SHA256).Hash.ToLowerInvariant())"
)
$ev | Set-Content -LiteralPath (Join-Path $run 'build-evidence.txt') -Encoding utf8

$markers = @(
    "driver-manager: accepted boot manifest manifest:$ModuleTag (id $DriverId)",
    'windows DbgPrintEx test: IOCTL and functional rejection PASS',
    'windows DbgPrintEx bad ioctl status = 3221225488',
    'windows DbgPrintEx client: initial phase PASS',
    'windows-driver-compat: DriverUnload starting',
    'windows-driver-compat: DriverUnload completed',
    'windows-driver-compat: orderly stop completed',
    'windows driver runner exit status = 0',
    "driver-manager: started manifest $DriverId ($DriverName)",
    'windows DbgPrintEx test: post-restart IOCTL PASS',
    'windows DbgPrintEx client: PASS',
    'windows real driver control test: PASS',
    'M9-OK', 'M10 driver isolation active')
$ordered = @(
    'windows DbgPrintEx client: initial phase PASS',
    "driver-manager: orderly stop requested for $DriverName (id $DriverId)",
    'windows-driver-compat: DriverUnload starting',
    'windows-driver-compat: DriverUnload completed',
    'windows-driver-compat: orderly stop completed',
    "driver-manager: started manifest $DriverId ($DriverName)",
    'windows DbgPrintEx test: post-restart IOCTL PASS')
$badPatterns = @('KERNEL PANIC', 'windows driver guest fault', 'windows driver runner exit status = [1-9]',
    'windows DbgPrintEx client: FAIL', 'windows real driver control test: FAIL',
    'windows-driver-compat: DriverEntry execution failed', 'namespace links leaked at unload')

function Get-DbgGateState([string]$text) {
    $bad = $false
    foreach ($bp in $badPatterns) { if ($text -match $bp) { $bad = $true; break } }
    $missing = @($markers | Where-Object { -not $text.Contains($_) })
    $pos = -1; $orderErr = ''
    foreach ($item in $ordered) {
        $next = $text.IndexOf($item, [StringComparison]::Ordinal)
        if ($next -lt 0 -or $next -le $pos) { $orderErr = "missing or out of order: $item"; break }
        $pos = $next
    }
    return @{ Bad = $bad; Missing = $missing; OrderErr = $orderErr }
}

$qargs = @('-machine', 'q35', '-m', '1024', '-smp', '4', '-accel', 'tcg',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
    '-drive', "format=raw,file=fat:rw:$esp",
    '-serial', "file:$serialLog", '-serial', 'null', '-display', 'none', '-no-reboot', '-no-shutdown')
$p = Start-Process -FilePath $Qemu -ArgumentList $qargs -PassThru -WindowStyle Hidden
$st = $null
$t = ''
try {
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $t = Read-Shared $serialLog
        $st = Get-DbgGateState $t
        if ($st.Bad -or (-not $st.Missing.Count -and -not $st.OrderErr)) { break }
        if ($p.HasExited) { break }
    }
    Start-Sleep -Seconds 1
    $t = Read-Shared $serialLog
    $st = Get-DbgGateState $t
} finally {
    if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
}

$lines = [System.Collections.Generic.List[string]]::new()
$lines.Add("label: dbgprint run dir: $run")
$lines.Add("bad=$($st.Bad) missing=$($st.Missing.Count) orderErr=$($st.OrderErr)")
foreach ($m in $st.Missing) { $lines.Add("MISSING: $m") }
foreach ($l in ($t -split "`r?`n" | Where-Object { $_ -match 'DbgPrintEx|KimiWdmDbg|windows real driver|DriverUnload|orderly stop|exit status|started manifest|DriverEntry|M9-OK|M10|PANIC' })) {
    $lines.Add($l.TrimEnd())
}
$lines | Set-Content -LiteralPath $runLog -Encoding utf8
$lines | ForEach-Object { Write-Output $_ }
if ($st.Bad -or $st.Missing.Count -ne 0 -or $st.OrderErr) {
    throw "Windows DbgPrintEx QEMU gate failed; inspect $serialLog"
}
Write-Output 'Windows DbgPrintEx fixture IOCTL+lifecycle+restart QEMU PASS'
