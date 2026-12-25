param(
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-vsnwprintf-qemu',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$KernelImage = '',
    [ValidateRange(60, 900)][int]$WaitSeconds = 150,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [switch]$SkipHostPreflight
)

# OS QEMU acceptance of bounded _vsnwprintf slice:
# positive lifecycle + restart + Ring3 IOCTL verification of fit/truncation/Count
# bounds, plus driver-internal negative matrix (14 classes) in DriverEntry and IOCTL.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$controlSource = 'kernel/user/windows_vsnwprintf_control_test.c'
$dataSource = 'kernel/user/windows_vsnwprintf_client.c'
$clientConfig = 'config/driver-windows-vsnwprintf-client.json'
$requiredInputs = @($base, $firmwarePath, $linkerScript, $clang, $linker, $Qemu,
    $controlSource, $dataSource, $clientConfig)
if ($KernelImage) { $requiredInputs += $KernelImage } else { $LibraryDirectory = (Resolve-Path -LiteralPath $LibraryDirectory).Path; $requiredInputs += $LibraryDirectory }
foreach ($r in $requiredInputs) {
    if (-not (Test-Path -LiteralPath $r)) { throw "Missing required input: $r" }
}

function Invoke-Logged([string]$stepName, [scriptblock]$block) {
    $savedEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $block 2>&1 | Tee-Object -Variable captured | Out-Host
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $savedEap }
    if ($code -ne 0) { throw "$stepName failed with exit code $code" }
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
$runBase = Join-Path $runRoot $label
New-Item -ItemType Directory -Force -Path $runBase | Out-Null

$kernelSrc = ''
if ($KernelImage) {
    $kernelSrc = (Resolve-Path -LiteralPath $KernelImage).Path
} else {
    $kernelWork = Join-Path $runBase 'kernel-build'
    Invoke-Logged 'isolated kernel build' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-x86_64-kernel-isolated.ps1' `
            -OutputDirectory $kernelWork -LibraryDirectory $LibraryDirectory -LLVM $LLVM
    }
    $kernelSrc = Join-Path $kernelWork 'kernel.elf'
}

if (-not $SkipHostPreflight) {
    Invoke-Logged 'vsnwprintf host preflight' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/test-windows-vsnwprintf-host.ps1'
    }
}

Invoke-Logged 'fixture build' {
    & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-windows-wdm-vsnwprintf-fixture.ps1'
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

$sys = Join-Path $root 'build/windows-wdm-vsnwprintf-fixture/wdm_vsnw.sys'
$pkgDir = Join-Path $runBase 'pkg-pos'
New-Item -ItemType Directory -Force -Path $pkgDir | Out-Null
Invoke-Logged 'package KimiVsnw' {
    & python 'scripts/package-windows-driver-compat.py' $sys `
        '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
        '--service-name' 'KimiVsnw' '--driver-id' '65180' `
        '--driver-name' 'KimiVsnw' '--module-tag' 'driver:windows-vsnw' `
        '--output' (Join-Path $pkgDir 'vsnw-runner.elf') `
        '--manifest-output' (Join-Path $pkgDir 'vsnw.manifest')
}
$stFile = Get-ChildItem -LiteralPath $pkgDir -Filter '*.staging.json' | Select-Object -First 1
$st = (Get-Content -LiteralPath $stFile.FullName -Raw | ConvertFrom-Json)

$run = Join-Path $runBase 'positive'
$esp = Join-Path $run 'esp'
New-Item -ItemType Directory -Force -Path $run | Out-Null
Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
Copy-Item -LiteralPath $kernelSrc -Destination (Join-Path $esp 'kernel.elf') -Force
foreach ($rel in @($st.runner_file, $st.manifest_file, $st.module_image_source)) {
    Copy-Item -LiteralPath (Join-Path $pkgDir $rel) -Destination (Join-Path $esp $rel) -Force
}

$extra = @(
    "    module_path: boot():/$($st.runner_file)",
    "    module_string: $($st.module_tag)",
    "    module_path: boot():/$($st.manifest_file)",
    "    module_string: $($st.manifest_tag)",
    "    module_path: boot():/$($st.module_image_source)",
    "    module_string: $($st.module_image_tag)"
)

$dObj = Join-Path $run 'vsnw-client.o'; $dElf = Join-Path $run 'vsnw-client.elf'
$dMan = Join-Path $run 'vsnw-client.manifest'
Build-Client $dataSource $dObj $dElf ''
Invoke-Logged 'data client manifest' { & node 'scripts/make-driver-manifest.js' $clientConfig $dMan }
Copy-Item -LiteralPath $dElf -Destination (Join-Path $esp 'vsnw-client.elf') -Force
Copy-Item -LiteralPath $dMan -Destination (Join-Path $esp 'vsnw-client.manifest') -Force
$cc = Get-Content -LiteralPath $clientConfig -Raw | ConvertFrom-Json

$cObj = Join-Path $run 'vsnw-control.o'; $cElf = Join-Path $run 'vsnw-control.elf'
Build-Client $controlSource $cObj $cElf '-DTEST_DRIVER_ID=65180ULL'
Copy-Item -LiteralPath $cElf -Destination (Join-Path $esp 'vsnw-control.elf') -Force
$extra += @(
    '    module_path: boot():/vsnw-client.elf',
    "    module_string: $($cc.image_module)",
    '    module_path: boot():/vsnw-client.manifest',
    "    module_string: manifest:$($cc.image_module)",
    '    module_path: boot():/vsnw-control.elf',
    '    module_string: user:windows-driver-stop-test')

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
$tmplPath = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($tmplPath, $tmpl.TrimEnd() + "`n" + ($extra -join "`n") + "`n", [Text.Encoding]::ASCII)
Invoke-Logged 'limine config positive' { & node 'scripts/make-limine-config.js' $tmplPath $esp $cfg }

$ev = @("git HEAD: $((git rev-parse HEAD) -join '')",
    "kernel.elf SHA-256: $((Get-FileHash -LiteralPath (Join-Path $esp 'kernel.elf') -Algorithm SHA256).Hash.ToLowerInvariant())",
    "runner SHA-256: $((Get-FileHash -LiteralPath (Join-Path $esp $st.runner_file) -Algorithm SHA256).Hash.ToLowerInvariant())")
$ev | Set-Content -LiteralPath (Join-Path $run 'build-evidence.txt') -Encoding utf8

$serial = Join-Path $run 'serial.log'
$qargs = @('-machine', 'q35', '-m', '1024', '-smp', '4', '-accel', 'tcg',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
    '-drive', "format=raw,file=fat:rw:$esp",
    '-serial', "file:$serial", '-serial', 'null', '-display', 'none', '-no-reboot', '-no-shutdown')
$p = Start-Process -FilePath $Qemu -ArgumentList $qargs -PassThru -WindowStyle Hidden
$bad = $false; $missing = @(); $orderErr = ''
try {
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    $markers = @(
        'driver-manager: accepted boot manifest manifest:driver:windows-vsnw (id 65180)',
        'windows _vsnwprintf bad ioctl status = 3221225488',
        'windows _vsnwprintf client: initial phase PASS',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'windows driver runner exit status = 0',
        'driver-manager: started manifest 65180 (KimiVsnw)',
        'windows _vsnwprintf test: post-restart IOCTL PASS',
        'windows _vsnwprintf client: PASS',
        'windows real driver control test: PASS',
        'M9-OK', 'M10 driver isolation active')
    $ordered = @(
        'windows _vsnwprintf client: initial phase PASS',
        'driver-manager: orderly stop requested for KimiVsnw (id 65180)',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'driver-manager: started manifest 65180 (KimiVsnw)',
        'windows _vsnwprintf test: post-restart IOCTL PASS')
    $badPatterns = @('KERNEL PANIC', 'windows driver guest fault', 'windows driver runner exit status = [1-9]',
        'windows _vsnwprintf client: FAIL', 'windows real driver control test: FAIL',
        'windows-driver-compat: DriverEntry execution failed')
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $t = Read-Shared $serial
        $bad = $false
        foreach ($bp in $badPatterns) { if ($t -match $bp) { $bad = $true; break } }
        $missing = @($markers | Where-Object { -not $t.Contains($_) })
        $pos = -1; $orderErr = ''
        foreach ($item in $ordered) {
            $next = $t.IndexOf($item, [StringComparison]::Ordinal)
            if ($next -lt 0 -or $next -le $pos) { $orderErr = "missing or out of order: $item"; break }
            $pos = $next
        }
        if ($bad -or (-not $missing.Count -and -not $orderErr)) { break }
        if ($p.HasExited) { break }
    }
    Start-Sleep -Seconds 1
    $t = Read-Shared $serial
    $bad = $false
    foreach ($bp in $badPatterns) { if ($t -match $bp) { $bad = $true } }
    $missing = @($markers | Where-Object { -not $t.Contains($_) })
    $pos = -1; $orderErr = ''
    foreach ($item in $ordered) {
        $next = $t.IndexOf($item, [StringComparison]::Ordinal)
        if ($next -lt 0 -or $next -le $pos) { $orderErr = "missing or out of order: $item"; break }
        $pos = $next
    }
    $lines = [System.Collections.Generic.List[string]]::new()
    $lines.Add("label: positive run dir: $run")
    $lines.Add("bad=$bad missing=$($missing.Count) orderErr=$orderErr")
    foreach ($m in $missing) { $lines.Add("MISSING: $m") }
    foreach ($l in ($t -split "`r?`n" | Where-Object { $_ -match '_vsnwprintf|KimiVsnw|windows real driver|DriverUnload|orderly stop|exit status|started manifest|DriverEntry|guest fault|M9-OK|M10|PANIC' })) {
        $lines.Add($l.TrimEnd())
    }
    $runLog = Join-Path $run 'run.log'
    $lines | Set-Content -LiteralPath $runLog -Encoding utf8
    $lines | ForEach-Object { Write-Output $_ }
    if ($bad -or $missing.Count -ne 0 -or $orderErr) { throw 'vsnwprintf QEMU positive gate failed' }
    Write-Output 'Windows _vsnwprintf positive+negative-input QEMU PASS'
} finally {
    if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
}
