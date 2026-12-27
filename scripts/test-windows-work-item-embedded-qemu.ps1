param(
    [ValidateSet('All', 'positive', 'negative')][string]$Mode = 'All',
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-work-item-embedded-qemu',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$KernelImage = '',
    [ValidateRange(60, 900)][int]$WaitSeconds = 120,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [switch]$SkipHostPreflight
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$controlSource = 'kernel/user/windows_embedded_wi_control_test.c'
$dataSource = 'kernel/user/windows_embedded_wi_client.c'
$clientConfig = 'config/driver-windows-embedded-wi-client.json'
$requiredInputs = @($base, $firmwarePath, $linkerScript, $clang, $linker, $Qemu, $clientConfig)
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
    Invoke-Logged 'embedded work item host preflight' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/test-windows-work-item-embedded-host.ps1'
    }
}

Invoke-Logged 'fixture build' {
    & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-windows-wdm-embedded-wi-fixture.ps1'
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

function Package-Emb([string]$sysFile, [int]$drvId, [string]$svcLabel, [string]$modTag, [string]$pkgDir) {
    New-Item -ItemType Directory -Force -Path $pkgDir | Out-Null
    Invoke-Logged "package $svcLabel" {
        & python 'scripts/package-windows-driver-compat.py' $sysFile `
            '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
            '--service-name' $svcLabel '--driver-id' "$drvId" `
            '--driver-name' $svcLabel '--module-tag' $modTag `
            '--output' (Join-Path $pkgDir 'embwi-runner.elf') `
            '--manifest-output' (Join-Path $pkgDir 'embwi.manifest')
    }
    $stFile = Get-ChildItem -LiteralPath $pkgDir -Filter '*.staging.json' | Select-Object -First 1
    return @{ Dir = $pkgDir; Staging = (Get-Content -LiteralPath $stFile.FullName -Raw | ConvertFrom-Json) }
}

function Stage-EmbRun([string]$runName, $pkg, [bool]$withDataClient, [int]$targetDriverId) {
    $run = Join-Path $runBase $runName
    $esp = Join-Path $run 'esp'
    New-Item -ItemType Directory -Force -Path $run | Out-Null
    Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
    Copy-Item -LiteralPath $kernelSrc -Destination (Join-Path $esp 'kernel.elf') -Force
    $st = $pkg.Staging
    $pdir = $pkg.Dir
    foreach ($rel in @($st.runner_file, $st.manifest_file, $st.module_image_source)) {
        Copy-Item -LiteralPath (Join-Path $pdir $rel) -Destination (Join-Path $esp $rel) -Force
    }

    $extra = @(
        "    module_path: boot():/$($st.runner_file)",
        "    module_string: $($st.module_tag)",
        "    module_path: boot():/$($st.manifest_file)",
        "    module_string: $($st.manifest_tag)",
        "    module_path: boot():/$($st.module_image_source)",
        "    module_string: $($st.module_image_tag)"
    )
    if ($withDataClient) {
        $dObj = Join-Path $run 'embwi-client.o'; $dElf = Join-Path $run 'embwi-client.elf'
        $dMan = Join-Path $run 'embwi-client.manifest'
        Build-Client $dataSource $dObj $dElf ''
        Invoke-Logged 'data client manifest' { & node 'scripts/make-driver-manifest.js' $clientConfig $dMan }
        Copy-Item -LiteralPath $dElf -Destination (Join-Path $esp 'embwi-client.elf') -Force
        Copy-Item -LiteralPath $dMan -Destination (Join-Path $esp 'embwi-client.manifest') -Force
        $cc = Get-Content -LiteralPath $clientConfig -Raw | ConvertFrom-Json
        $extra += @(
            '    module_path: boot():/embwi-client.elf',
            "    module_string: $($cc.image_module)",
            '    module_path: boot():/embwi-client.manifest',
            "    module_string: manifest:$($cc.image_module)",
            '    module_path: boot():/embwi-control.elf',
            '    module_string: user:windows-driver-stop-test')
        $cObj = Join-Path $run 'embwi-control.o'; $cElf = Join-Path $run 'embwi-control.elf'
        Build-Client $controlSource $cObj $cElf "-DTEST_DRIVER_ID=$($targetDriverId)ULL"
        Copy-Item -LiteralPath $cElf -Destination (Join-Path $esp 'embwi-control.elf') -Force
    }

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
    Invoke-Logged "limine config $runName" { & node 'scripts/make-limine-config.js' $tmplPath $esp $cfg }

    $ev = @("git HEAD: $((git rev-parse HEAD) -join '')",
        "kernel.elf SHA-256: $((Get-FileHash -LiteralPath (Join-Path $esp 'kernel.elf') -Algorithm SHA256).Hash.ToLowerInvariant())",
        "runner SHA-256: $((Get-FileHash -LiteralPath (Join-Path $esp $st.runner_file) -Algorithm SHA256).Hash.ToLowerInvariant())")
    $ev | Set-Content -LiteralPath (Join-Path $run 'build-evidence.txt') -Encoding utf8
    return @{ RunDir = $run; Esp = $esp; Serial = (Join-Path $run 'serial.log'); RunLog = (Join-Path $run 'run.log') }
}

function Invoke-EmbGate([string]$gateLabel, $paths, [string[]]$markers, [string[]]$ordered, [string[]]$badPatterns, [string]$passLine) {
    $qargs = @('-machine', 'q35', '-m', '1024', '-smp', '4', '-accel', 'tcg',
        '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
        '-drive', "format=raw,file=fat:rw:$($paths.Esp)",
        '-serial', "file:$($paths.Serial)", '-serial', 'null', '-display', 'none', '-no-reboot', '-no-shutdown')
    $p = Start-Process -FilePath $Qemu -ArgumentList $qargs -PassThru -WindowStyle Hidden
    $bad = $false; $missing = @(); $orderErr = ''
    try {
        $deadline = (Get-Date).AddSeconds($WaitSeconds)
        while ((Get-Date) -lt $deadline) {
            Start-Sleep -Milliseconds 1000
            $t = Read-Shared $paths.Serial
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
        $t = Read-Shared $paths.Serial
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
        $lines.Add("label: $gateLabel run dir: $($paths.RunDir)")
        $lines.Add("bad=$bad missing=$($missing.Count) orderErr=$orderErr")
        foreach ($m in $missing) { $lines.Add("MISSING: $m") }
        foreach ($l in ($t -split "`r?`n" | Where-Object { $_ -match 'EmbeddedWI|KimiEmb|work item|work items|windows real driver|DriverUnload|orderly stop|exit status|started manifest|DriverEntry|guest fault|M9-OK|M10|PANIC' })) {
            $lines.Add($l.TrimEnd())
        }
        $lines | Set-Content -LiteralPath $paths.RunLog -Encoding utf8
        $lines | ForEach-Object { Write-Output $_ }
        if ($bad -or $missing.Count -ne 0 -or $orderErr) { throw "EmbeddedWI QEMU gate failed: $gateLabel" }
        Write-Output $passLine
    } finally {
        if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
}

if ($Mode -in @('All', 'positive')) {
    $sys = Join-Path $root 'build/windows-wdm-embedded-wi-fixture/wdm_embwi.sys'
    $pkg = Package-Emb $sys 65240 'KimiEmbWI' 'driver:windows-emb-wi' (Join-Path $runBase 'pkg-pos')
    $paths = Stage-EmbRun 'positive' $pkg $true 65240
    $markers = @(
        'driver-manager: accepted boot manifest manifest:driver:windows-emb-wi (id 65240)',
        'windows EmbeddedWI sizeof/storage-preserved/boot-drain PASS',
        'windows EmbeddedWI uninit-reinit-queue-drain PASS',
        'windows EmbeddedWI callback self-uninit x2 cycle PASS',
        'windows EmbeddedWI bad ioctl status = 3221225488',
        'windows EmbeddedWI client: initial phase PASS',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'windows driver runner exit status = 0',
        'driver-manager: started manifest 65240 (KimiEmbWI)',
        'windows EmbeddedWI test: post-restart IOCTL PASS',
        'windows EmbeddedWI client: PASS',
        'windows real driver control test: PASS',
        'M9-OK', 'M10 driver isolation active')
    $ordered = @(
        'windows EmbeddedWI sizeof/storage-preserved/boot-drain PASS',
        'windows EmbeddedWI uninit-reinit-queue-drain PASS',
        'windows EmbeddedWI callback self-uninit x2 cycle PASS',
        'windows EmbeddedWI client: initial phase PASS',
        'driver-manager: orderly stop requested for KimiEmbWI (id 65240)',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'driver-manager: started manifest 65240 (KimiEmbWI)',
        'windows EmbeddedWI test: post-restart IOCTL PASS')
    $bad = @('KERNEL PANIC', 'windows driver guest fault', 'windows driver runner exit status = [1-9]',
        'windows EmbeddedWI client: FAIL', 'windows real driver control test: FAIL',
        'windows-driver-compat: DriverEntry execution failed', 'work item drain failed',
        'work items leaked', 'orderly stop failed')
    Invoke-EmbGate 'positive' $paths $markers $ordered $bad 'Windows EmbeddedWI positive QEMU PASS'
}

if ($Mode -in @('All', 'negative')) {
    $negs = @(
        @{ Mode = 1; Id = 65250; Name = 'KimiEmbN1'; Tag = 'cross-free'; Note = 'IoFreeWorkItem on initialized item';
           Pass = 'Windows EmbeddedWI cross-free (free on initialized) negative QEMU PASS' },
        @{ Mode = 2; Id = 65251; Name = 'KimiEmbN2'; Tag = 'cross-uninit'; Note = 'IoUninitializeWorkItem on allocated item';
           Pass = 'Windows EmbeddedWI cross-uninit (uninit on allocated) negative QEMU PASS' },
        @{ Mode = 3; Id = 65252; Name = 'KimiEmbN3'; Tag = 'uninit-queued'; Note = 'uninitialize while queued';
           Pass = 'Windows EmbeddedWI uninitialize-while-queued negative QEMU PASS' },
        @{ Mode = 4; Id = 65253; Name = 'KimiEmbN4'; Tag = 'queue-after-uninit'; Note = 'queue after uninitialize';
           Pass = 'Windows EmbeddedWI queue-after-uninitialize negative QEMU PASS' },
        @{ Mode = 5; Id = 65254; Name = 'KimiEmbN5'; Tag = 'double-uninit'; Note = 'double uninitialize';
           Pass = 'Windows EmbeddedWI double-uninitialize negative QEMU PASS' },
        @{ Mode = 6; Id = 65255; Name = 'KimiEmbN6'; Tag = 'static-storage'; Note = 'non-pool static storage';
           Pass = 'Windows EmbeddedWI non-pool static storage negative QEMU PASS' },
        @{ Mode = 8; Id = 65256; Name = 'KimiEmbN8'; Tag = 'bad-io-object'; Note = 'IoObject DriverObject ownership';
           Pass = 'Windows EmbeddedWI IoObject non-device ownership negative QEMU PASS' }
    )
    foreach ($n in $negs) {
        $modTag = "driver:windows-emb-wi-neg$($n.Mode)"
        $manTag = "manifest:driver:windows-emb-wi-neg$($n.Mode)"
        $sysN = Join-Path $root "build/windows-wdm-embedded-wi-fixture/wdm_embwi_neg$($n.Mode).sys"
        $pkgN = Package-Emb $sysN $n.Id $n.Name $modTag (Join-Path $runBase "pkg-neg$($n.Mode)")
        $pathsN = Stage-EmbRun "neg$($n.Mode)-$($n.Tag)" $pkgN $false $n.Id
        $uPrefix = '[user:' + $n.Name + '] '
        $markersN = @(
            "driver-manager: accepted boot manifest $manTag (id $($n.Id))",
            ($uPrefix + 'windows-driver-compat: DriverEntry execution failed'),
            ($uPrefix + 'windows driver guest fault = 7'),
            ($uPrefix + 'windows driver entry NTSTATUS = 0'),
            ($uPrefix + 'windows driver runner exit status = 9'),
            'M9-OK', 'M10 driver isolation active')
        $orderedN = @(
            ($uPrefix + 'windows-driver-compat: DriverEntry execution failed'),
            ($uPrefix + 'windows driver guest fault = 7'),
            ($uPrefix + 'windows driver runner exit status = 9'))
        $badN = @('KERNEL PANIC', 'orderly stop completed', ($uPrefix + 'DriverEntry completed'))
        Invoke-EmbGate "neg$($n.Mode)-$($n.Tag)" $pathsN $markersN $orderedN $badN $n.Pass
    }

    # Mode 7: callback self-uninitialize then re-queue inside callback at idle drain.
    $modTag7 = 'driver:windows-emb-wi-neg7'
    $manTag7 = 'manifest:driver:windows-emb-wi-neg7'
    $sys7 = Join-Path $root 'build/windows-wdm-embedded-wi-fixture/wdm_embwi_neg7.sys'
    $pkg7 = Package-Emb $sys7 65257 'KimiEmbN7' $modTag7 (Join-Path $runBase 'pkg-neg7')
    $paths7 = Stage-EmbRun 'neg7-self-uninit-then-queue' $pkg7 $false 65257
    $uPrefix7 = '[user:KimiEmbN7] '
    $markers7 = @(
        "driver-manager: accepted boot manifest $manTag7 (id 65257)",
        'WorkItem callback failed guest fault',
        ($uPrefix7 + 'windows-driver-compat: work item drain failed'),
        ($uPrefix7 + 'windows driver runner exit status = 44'),
        'M9-OK', 'M10 driver isolation active')
    $ordered7 = @(
        'WorkItem callback failed guest fault',
        ($uPrefix7 + 'windows-driver-compat: work item drain failed'),
        ($uPrefix7 + 'windows driver runner exit status = 44'))
    $bad7 = @('KERNEL PANIC', 'orderly stop completed')
    Invoke-EmbGate 'neg7-self-uninit-then-queue' $paths7 $markers7 $ordered7 $bad7 'Windows EmbeddedWI callback self-uninit-then-queue negative QEMU PASS'
}
