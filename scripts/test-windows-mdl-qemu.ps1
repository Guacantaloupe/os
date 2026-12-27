param(
    [ValidateSet('All', 'positive', 'negative')][string]$Mode = 'All',
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-mdl-qemu',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$KernelImage = '',
    [ValidateRange(60, 900)][int]$WaitSeconds = 240,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [switch]$SkipHostPreflight
)

# Prepared for MDL OS QEMU verification ONLY after deepseek's explicit all-clear.
# Must not be run during the current QEMU-silence window.

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$controlSource = 'kernel/user/windows_mdl_control_test.c'
$dataSource = 'kernel/user/windows_mdl_client.c'
$clientConfig = 'config/driver-windows-mdl-client.json'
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
    Invoke-Logged 'MDL host preflight' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/test-windows-mdl-host.ps1'
    }
}

Invoke-Logged 'fixture build' {
    & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-windows-mdl-fixture.ps1'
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

function Package-Mdl([string]$sysFile, [int]$drvId, [string]$svcLabel, [string]$modTag, [string]$pkgDir) {
    New-Item -ItemType Directory -Force -Path $pkgDir | Out-Null
    Invoke-Logged "package $svcLabel" {
        & python 'scripts/package-windows-driver-compat.py' $sysFile `
            '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
            '--service-name' $svcLabel '--driver-id' "$drvId" `
            '--driver-name' $svcLabel '--module-tag' $modTag `
            '--output' (Join-Path $pkgDir 'mdl-runner.elf') `
            '--manifest-output' (Join-Path $pkgDir 'mdl.manifest')
    }
    $stFile = Get-ChildItem -LiteralPath $pkgDir -Filter '*.staging.json' | Select-Object -First 1
    return @{ Dir = $pkgDir; Staging = (Get-Content -LiteralPath $stFile.FullName -Raw | ConvertFrom-Json) }
}

function Stage-MdlRun([string]$runName, $pkg, [bool]$withDataClient, [int]$targetDriverId) {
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
        $dObj = Join-Path $run 'mdl-client.o'; $dElf = Join-Path $run 'mdl-client.elf'
        $dMan = Join-Path $run 'mdl-client.manifest'
        Build-Client $dataSource $dObj $dElf ''
        Invoke-Logged 'data client manifest' { & node 'scripts/make-driver-manifest.js' $clientConfig $dMan }
        Copy-Item -LiteralPath $dElf -Destination (Join-Path $esp 'mdl-client.elf') -Force
        Copy-Item -LiteralPath $dMan -Destination (Join-Path $esp 'mdl-client.manifest') -Force
        $cc = Get-Content -LiteralPath $clientConfig -Raw | ConvertFrom-Json
        $extra += @(
            '    module_path: boot():/mdl-client.elf',
            "    module_string: $($cc.image_module)",
            '    module_path: boot():/mdl-client.manifest',
            "    module_string: manifest:$($cc.image_module)",
            '    module_path: boot():/mdl-control.elf',
            '    module_string: user:windows-driver-stop-test')
        $cObj = Join-Path $run 'mdl-control.o'; $cElf = Join-Path $run 'mdl-control.elf'
        Build-Client $controlSource $cObj $cElf "-DTEST_DRIVER_ID=$($targetDriverId)ULL"
        Copy-Item -LiteralPath $cElf -Destination (Join-Path $esp 'mdl-control.elf') -Force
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

function Invoke-MdlGate([string]$gateLabel, $paths, [string[]]$markers, [string[]]$ordered, [string[]]$badPatterns, [string]$passLine) {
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
        foreach ($l in ($t -split "`r?`n" | Where-Object { $_ -match 'MDL|KimiMdl|DriverUnload|orderly stop|exit status|started manifest|DriverEntry|guest fault|M9-OK|M10|PANIC' })) {
            $lines.Add($l.TrimEnd())
        }
        $lines | Set-Content -LiteralPath $paths.RunLog -Encoding utf8
        $lines | ForEach-Object { Write-Output $_ }
        if ($bad -or $missing.Count -ne 0 -or $orderErr) { throw "MDL QEMU gate failed: $gateLabel" }
        Write-Output $passLine
    } finally {
        if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
}

if ($Mode -in @('All', 'positive')) {
    $sys = Join-Path $root 'build/windows-mdl-fixture/wdm_mdl.sys'
    $pkg = Package-Mdl $sys 65280 'KimiMdl' 'driver:windows-mdl' (Join-Path $runBase 'pkg-pos')
    $paths = Stage-MdlRun 'positive' $pkg $true 65280
    $markers = @(
        'driver-manager: accepted boot manifest manifest:driver:windows-mdl (id 65280)',
        'windows MDL nonpaged build inline-sys-VA selfcheck PASS',
        'windows MDL IOCTL cycle IoFreeMdl keeps pool buffer alive PASS',
        'windows MDL KernelMode map no-bugcheck NULL fail-closed PASS',
        'windows MDL bad ioctl status = 3221225488',
        'windows MDL client: initial phase PASS',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'windows driver runner exit status = 0',
        'driver-manager: started manifest 65280 (KimiMdl)',
        'windows MDL test: post-restart IOCTL PASS',
        'windows MDL client: PASS',
        'windows real driver control test: PASS',
        'M9-OK', 'M10 driver isolation active')
    $ordered = @(
        'windows MDL nonpaged build inline-sys-VA selfcheck PASS',
        'windows MDL IOCTL cycle IoFreeMdl keeps pool buffer alive PASS',
        'windows MDL KernelMode map no-bugcheck NULL fail-closed PASS',
        'windows MDL client: initial phase PASS',
        'driver-manager: orderly stop requested for KimiMdl (id 65280)',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'driver-manager: started manifest 65280 (KimiMdl)',
        'windows MDL test: post-restart IOCTL PASS')
    $bad = @('KERNEL PANIC', 'windows driver guest fault', 'windows driver runner exit status = [1-9]',
        'windows MDL client: FAIL', 'windows real driver control test: FAIL',
        'windows-driver-compat: DriverEntry execution failed', 'orderly stop failed')
    Invoke-MdlGate 'positive' $paths $markers $ordered $bad 'Windows MDL positive QEMU PASS'
}

if ($Mode -in @('All', 'negative')) {
    $negs = @(
        @{ Mode = 1; Id = 65290; Name = 'KimiMdlN1'; Tag = 'quota-true'; Note = 'IoAllocateMdl ChargeQuota=TRUE';
           Pass = 'Windows MDL IoAllocateMdl ChargeQuota negative QEMU PASS' },
        @{ Mode = 2; Id = 65291; Name = 'KimiMdlN2'; Tag = 'secondary-no-irp'; Note = 'SecondaryBuffer without Irp';
           Pass = 'Windows MDL SecondaryBuffer without Irp negative QEMU PASS' },
        @{ Mode = 3; Id = 65292; Name = 'KimiMdlN3'; Tag = 'static-buffer-build'; Note = 'non-pool static buffer build';
           Pass = 'Windows MDL non-pool static buffer build negative QEMU PASS' },
        @{ Mode = 4; Id = 65293; Name = 'KimiMdlN4'; Tag = 'free-pool-as-mdl'; Note = 'IoFreeMdl on non-MDL pool buffer';
           Pass = 'Windows MDL IoFreeMdl non-MDL pool buffer negative QEMU PASS' },
        @{ Mode = 5; Id = 65294; Name = 'KimiMdlN5'; Tag = 'unmap-nonpaged-mdl'; Note = 'MmUnmapLockedPages on nonpaged MDL';
           Pass = 'Windows MDL MmUnmapLockedPages on nonpaged MDL negative QEMU PASS' },
        @{ Mode = 6; Id = 65295; Name = 'KimiMdlN6'; Tag = 'map-bugcheck-true'; Note = 'MmMapLockedPagesSpecifyCache BugCheckOnFailure=TRUE';
           Pass = 'Windows MDL map BugCheckOnFailure TRUE fail-closed negative QEMU PASS' },
        @{ Mode = 7; Id = 65296; Name = 'KimiMdlN7'; Tag = 'map-usermode'; Note = 'MmMapLockedPagesSpecifyCache UserMode unsupported';
           Pass = 'Windows MDL map UserMode fail-closed negative QEMU PASS' }
    )
    foreach ($n in $negs) {
        $modTag = "driver:windows-mdl-neg$($n.Mode)"
        $manTag = "manifest:driver:windows-mdl-neg$($n.Mode)"
        $sysN = Join-Path $root "build/windows-mdl-fixture/wdm_mdl_neg$($n.Mode).sys"
        $pkgN = Package-Mdl $sysN $n.Id $n.Name $modTag (Join-Path $runBase "pkg-neg$($n.Mode)")
        $pathsN = Stage-MdlRun "neg$($n.Mode)-$($n.Tag)" $pkgN $false $n.Id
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
        Invoke-MdlGate "neg$($n.Mode)-$($n.Tag)" $pathsN $markersN $orderedN $badN $n.Pass
    }
}
