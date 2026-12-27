param(
    [ValidateSet('All', 'null', 'volume', 'wdboot')][string]$Mode = 'All',
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-real-drivers-qemu',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$KernelImage = '',
    [string]$NullDriverPath = 'C:\Windows\System32\drivers\null.sys',
    [string]$VolumeDriverPath = 'C:\Windows\System32\drivers\volume.sys',
    [string]$WdDriverPath = 'C:\Windows\System32\drivers\WdBoot.sys',
    [ValidateRange(60, 900)][int]$WaitSeconds = 180,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [int]$NullDriverId = 65060,
    [int]$VolumeDriverId = 65070,
    [int]$WdDriverId = 65080,
    [switch]$SkipHostPreflight
)

# OS-internal QEMU verification of real Microsoft inbox drivers using fresh
# runners built from this checkout. Never executes .sys on the Windows host
# kernel. Uses the supplied stable -KernelImage when provided.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$nullClientConfig = 'config/driver-windows-real-null-client.json'
$nullSource = (Resolve-Path -LiteralPath $NullDriverPath).Path
$volumeSource = (Resolve-Path -LiteralPath $VolumeDriverPath).Path
$wdSource = (Resolve-Path -LiteralPath $WdDriverPath).Path

$requiredInputs = @($base, $firmwarePath, $linkerScript, $clang, $linker, $Qemu,
    $nullClientConfig, $nullSource, $volumeSource, $wdSource)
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

$kernelWork = Join-Path $runRoot "$label-kernel"
New-Item -ItemType Directory -Force -Path $kernelWork | Out-Null
if ($KernelImage) {
    $kernelSrc = (Resolve-Path -LiteralPath $KernelImage).Path
} else {
    Invoke-Logged 'isolated kernel build' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-x86_64-kernel-isolated.ps1' `
            -OutputDirectory (Join-Path $kernelWork 'build') -LibraryDirectory $LibraryDirectory -LLVM $LLVM
    }
    $kernelSrc = Join-Path $kernelWork 'build/kernel.elf'
}

if (-not $SkipHostPreflight) {
    Invoke-Logged 'host preflight' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/test-windows-wdm-namespace-host.ps1'
    }
}

function Build-Client([string]$source, [string]$outDir, [string]$outElf, [string[]]$extraFlags) {
    $obj = Join-Path $outDir ([IO.Path]::GetFileNameWithoutExtension($outElf) + '.o')
    $flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
        '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mcmodel=small', '-mno-red-zone',
        '-mstackrealign', '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include')
    if ($extraFlags) { $flags += $extraFlags }
    $flags += @('-c', $source, '-o', $obj)
    Invoke-Logged "client compile $source" { & $clang @flags }
    Invoke-Logged "client link $outElf" { & $linker '-T' $linkerScript '-o' $outElf $obj }
}

function Package-Driver([string]$sysPath, [int]$id, [string]$service, [string]$driverName, [string]$tag, [string]$pkgDir, [string]$elfName, [string]$manName) {
    New-Item -ItemType Directory -Force -Path $pkgDir | Out-Null
    Invoke-Logged "package $driverName" {
        & python 'scripts/package-windows-driver-compat.py' $sysPath `
            '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
            '--service-name' $service '--driver-id' "$id" `
            '--driver-name' $driverName '--module-tag' $tag `
            '--output' (Join-Path $pkgDir $elfName) `
            '--manifest-output' (Join-Path $pkgDir $manName)
    }
    Invoke-Logged "audit $driverName imports" {
        & python 'scripts/audit-windows-driver-imports.py' $sysPath `
            '--profile' 'nt_io_device_10_0_26100_9974'
    }
    $stagingFile = Get-ChildItem -LiteralPath $pkgDir -Filter '*.staging.json' | Select-Object -First 1
    if (-not $stagingFile) { throw "staging json missing in $pkgDir" }
    return Get-Content -LiteralPath $stagingFile.FullName -Raw | ConvertFrom-Json
}

function Stage-BaseEsp([string]$run, $staging, [bool]$dropBaseNull) {
    $esp = Join-Path $run 'esp'
    Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
    Copy-Item -LiteralPath $kernelSrc -Destination (Join-Path $esp 'kernel.elf') -Force
    foreach ($rel in @($staging.runner_file, $staging.manifest_file, $staging.module_image_source)) {
        Copy-Item -LiteralPath (Join-Path $stagingPkgRoot $rel) -Destination (Join-Path $esp $rel) -Force
    }
    $cfg = Join-Path $esp 'limine.conf'
    $tmpl = [regex]::Replace([IO.File]::ReadAllText($cfg),
        '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)', '$1$2')
    $dropTags = @('user:windows-driver-stop-test')
    if ($dropBaseNull) {
        $dropTags += @('driver:windows-null', 'manifest:driver:windows-null',
            'driver:windows-null-io-test', 'manifest:driver:windows-null-io-test')
    }
    $pairs = [regex]::Matches($tmpl,
        '(?m)^[\t ]*module_path:[^\r\n]*\r?\n[\t ]*module_string:[\t ]*([^\r\n]+)\r?\n?')
    foreach ($pair in $pairs) {
        $t = $pair.Groups[1].Value.Trim()
        if ($t -in $dropTags -or ($dropBaseNull -and $t.StartsWith('driver-module:0000fde9:'))) {
            $tmpl = $tmpl.Replace($pair.Value, '')
        }
    }
    return @{ Esp = $esp; ConfigText = $tmpl; ConfigPath = $cfg }
}

function Write-EspAndEvidence([string]$run, $stageInfo, [string]$extraText, [string[]]$driverFiles, [string[]]$clientFiles) {
    $tmplPath = Join-Path $run 'limine-template.conf'
    [IO.File]::WriteAllText($tmplPath, $stageInfo.ConfigText.TrimEnd() + "`n" + $extraText.TrimEnd() + "`n", [Text.Encoding]::ASCII)
    Invoke-Logged 'limine config' { & node 'scripts/make-limine-config.js' $tmplPath $stageInfo.Esp $stageInfo.ConfigPath }
    $ev = @(
        "git HEAD: $((git rev-parse HEAD) -join '')",
        "kernel.elf SHA-256: $((Get-FileHash -LiteralPath (Join-Path $stageInfo.Esp 'kernel.elf') -Algorithm SHA256).Hash.ToLowerInvariant())"
    )
    foreach ($f in $driverFiles) {
        $v = (Get-Item -LiteralPath $f).VersionInfo.FileVersion
        $h = (Get-FileHash -LiteralPath $f -Algorithm SHA256).Hash.ToLowerInvariant()
        $ev += "driver source: $f version=$v SHA-256=$h"
    }
    foreach ($rel in (Get-ChildItem -LiteralPath $stageInfo.Esp -File | Where-Object { $_.Name -match 'real-|driver-module-' } | Sort-Object Name)) {
        $ev += ("  " + $rel.Name + " : " + (Get-FileHash -LiteralPath $rel.FullName -Algorithm SHA256).Hash.ToLowerInvariant())
    }
    $ev | Set-Content -LiteralPath (Join-Path $run 'build-evidence.txt') -Encoding utf8
    return @{ Esp = $stageInfo.Esp; Serial = (Join-Path $run 'serial.log'); RunLog = (Join-Path $run 'run.log'); RunDir = $run }
}

function Invoke-RealGate([string]$labelName, $paths, [string[]]$markers, [string[]]$ordered, [string[]]$badPatterns, [string]$passLine) {
    $serial = $paths.Serial
    $qargs = @('-machine', 'q35', '-m', '1024', '-smp', '4', '-accel', 'tcg',
        '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
        '-drive', "format=raw,file=fat:rw:$($paths.Esp)",
        '-serial', "file:$serial", '-serial', 'null', '-display', 'none', '-no-reboot', '-no-shutdown')
    $p = Start-Process -FilePath $Qemu -ArgumentList $qargs -PassThru -WindowStyle Hidden
    $bad = $false
    $missing = @()
    $orderErr = ''
    try {
        $deadline = (Get-Date).AddSeconds($WaitSeconds)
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
        $missing = @($markers | Where-Object { -not $t.Contains($_) })
        foreach ($bp in $badPatterns) { if ($t -match $bp) { $bad = $true } }
        $pos = -1; $orderErr = ''
        foreach ($item in $ordered) {
            $next = $t.IndexOf($item, [StringComparison]::Ordinal)
            if ($next -lt 0 -or $next -le $pos) { $orderErr = "missing or out of order: $item"; break }
            $pos = $next
        }
        $lines = [System.Collections.Generic.List[string]]::new()
        $lines.Add("label: $labelName run dir: $($paths.RunDir)")
        $lines.Add("bad=$bad missing=$($missing.Count) orderErr=$orderErr")
        foreach ($m in $missing) { $lines.Add("MISSING: $m") }
        foreach ($l in ($t -split "`r?`n" | Where-Object { $_ -match 'real Null|real driver|real-volume|volume|Null|DriverUnload|orderly stop|exit status|started manifest|DriverEntry|AddDevice|PnP|M9-OK|M10|PANIC' })) {
            $lines.Add($l.TrimEnd())
        }
        $lines | Set-Content -LiteralPath $paths.RunLog -Encoding utf8
        $lines | ForEach-Object { Write-Output $_ }
        if ($bad -or $missing.Count -ne 0 -or $orderErr) {
            throw "Windows real driver QEMU gate failed: $labelName"
        }
        Write-Output $passLine
    } finally {
        if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
}

$runDirBase = Join-Path $runRoot $label
New-Item -ItemType Directory -Force -Path $runDirBase | Out-Null

if ($Mode -in @('All', 'null')) {
    $nullModuleTag = 'driver:windows-real-null'
    $pkgDir = Join-Path $runDirBase 'null-pkg'
    $stagingPkgRoot = $pkgDir
    $staging = Package-Driver $nullSource $NullDriverId 'Null' 'Null' $nullModuleTag `
        $pkgDir 'real-null-runner.elf' 'real-null.manifest'
    $run = Join-Path $runDirBase 'null'
    New-Item -ItemType Directory -Force -Path $run | Out-Null
    $stageInfo = Stage-BaseEsp $run $staging $true

    $dElf = Join-Path $run 'real-null-client.elf'
    $dMan = Join-Path $run 'real-null-client.manifest'
    Build-Client 'kernel/user/windows_real_null_client.c' $run $dElf @()
    Invoke-Logged 'null client manifest' { & node 'scripts/make-driver-manifest.js' $nullClientConfig $dMan }
    Copy-Item -LiteralPath $dElf -Destination (Join-Path $stageInfo.Esp 'real-null-client.elf') -Force
    Copy-Item -LiteralPath $dMan -Destination (Join-Path $stageInfo.Esp 'real-null-client.manifest') -Force
    $cc = Get-Content -LiteralPath $nullClientConfig -Raw | ConvertFrom-Json

    $cElf = Join-Path $run 'real-null-control.elf'
    Build-Client 'kernel/user/windows_real_driver_control_test.c' $run $cElf @("-DTEST_DRIVER_ID=$($NullDriverId)ULL")
    Copy-Item -LiteralPath $cElf -Destination (Join-Path $stageInfo.Esp 'real-null-control.elf') -Force

    $extra = @(
        "    module_path: boot():/$($staging.runner_file)",
        "    module_string: $($staging.module_tag)",
        "    module_path: boot():/$($staging.manifest_file)",
        "    module_string: $($staging.manifest_tag)",
        "    module_path: boot():/$($staging.module_image_source)",
        "    module_string: $($staging.module_image_tag)",
        '    module_path: boot():/real-null-client.elf',
        "    module_string: $($cc.image_module)",
        '    module_path: boot():/real-null-client.manifest',
        "    module_string: manifest:$($cc.image_module)",
        '    module_path: boot():/real-null-control.elf',
        '    module_string: user:windows-driver-stop-test'
    ) -join "`n"
    $paths = Write-EspAndEvidence $run $stageInfo $extra @($nullSource) @($dElf, $cElf)
    $markers = @(
        "driver-manager: accepted boot manifest manifest:$nullModuleTag (id $NullDriverId)",
        'windows real Null test: WRITE/READ/QUERY_INFORMATION PASS',
        'windows real Null IOCTL unregistered major status = 3221225488',
        'windows real Null test: unregistered IOCTL and session survival PASS',
        'windows real Null test: OPEN_NAMED direct \Device\Null PASS',
        'windows real Null no symlink OPEN_NAMED status = 3221225524',
        'windows real Null test: no fabricated DosDevices symlink PASS',
        'windows real Null client: initial phase PASS',
        'windows real Null client: session left open',
        'windows real Null client: old session invalidated',
        'windows real Null test: post-restart OPEN_NAMED PASS',
        'windows real Null client: PASS',
        'windows real driver control test: STOP accepted',
        'windows real driver control test: RESTART accepted',
        'windows real driver control test: PASS',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'windows driver runner exit status = 0',
        'M9-OK', 'M10 driver isolation active')
    $ordered = @(
        'windows real Null client: session left open',
        "driver-manager: orderly stop requested for Null (id $NullDriverId)",
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        "driver-manager: started manifest $NullDriverId (Null)",
        'windows real Null test: post-restart OPEN_NAMED PASS',
        'windows real Null client: PASS')
    $bad = @('KERNEL PANIC', 'windows driver guest fault', 'windows driver runner exit status = [1-9]',
        'windows real Null client: FAIL', 'windows real driver control test: FAIL',
        'namespace links leaked at unload', 'windows-driver-compat: DriverEntry execution failed')
    Invoke-RealGate 'null' $paths $markers $ordered $bad 'Windows real Null.sys lifecycle+namespace+IOCTL QEMU PASS'
}

if ($Mode -in @('All', 'volume')) {
    $volModuleTag = 'driver:windows-real-volume'
    $pkgDir = Join-Path $runDirBase 'volume-pkg'
    $stagingPkgRoot = $pkgDir
    $staging = Package-Driver $volumeSource $VolumeDriverId 'volume' 'volume' $volModuleTag `
        $pkgDir 'real-volume-runner.elf' 'real-volume.manifest'
    $run = Join-Path $runDirBase 'volume'
    New-Item -ItemType Directory -Force -Path $run | Out-Null
    $stageInfo = Stage-BaseEsp $run $staging $true

    $cElf = Join-Path $run 'real-volume-control.elf'
    Build-Client 'kernel/user/windows_real_driver_control_test.c' $run $cElf @("-DTEST_DRIVER_ID=$($VolumeDriverId)ULL")
    Copy-Item -LiteralPath $cElf -Destination (Join-Path $stageInfo.Esp 'real-volume-control.elf') -Force

    $extra = @(
        "    module_path: boot():/$($staging.runner_file)",
        "    module_string: $($staging.module_tag)",
        "    module_path: boot():/$($staging.manifest_file)",
        "    module_string: $($staging.manifest_tag)",
        "    module_path: boot():/$($staging.module_image_source)",
        "    module_string: $($staging.module_image_tag)",
        '    module_path: boot():/real-volume-control.elf',
        '    module_string: user:windows-driver-stop-test'
    ) -join "`n"
    $paths = Write-EspAndEvidence $run $stageInfo $extra @($volumeSource) @($cElf)
    $markers = @(
        "driver-manager: accepted boot manifest manifest:$volModuleTag (id $VolumeDriverId)",
        'windows-driver-compat: DriverEntry completed; guest isolated',
        'windows-driver-compat: endpoint request service active',
        'windows real driver control test: STOP accepted',
        'windows real driver control test: RESTART accepted',
        'windows real driver control test: PASS',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'windows driver runner exit status = 0',
        'M9-OK', 'M10 driver isolation active')
    $ordered = @(
        "driver-manager: orderly stop requested for volume (id $VolumeDriverId)",
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'windows driver runner exit status = 0',
        "driver-manager: started manifest $VolumeDriverId (volume)",
        'windows real driver control test: PASS')
    $bad = @('KERNEL PANIC', 'windows driver guest fault', 'windows driver runner exit status = [1-9]',
        'windows real driver control test: FAIL', 'AddDevice did not attach a ready FDO',
        'START_DEVICE failed', 'windows-driver-compat: DriverEntry execution failed')
    Invoke-RealGate 'volume' $paths $markers $ordered $bad 'Windows real volume.sys lifecycle QEMU PASS'
}

if ($Mode -in @('All', 'wdboot')) {
    $wdModuleTag = 'driver:windows-real-wdboot'
    $pkgDir = Join-Path $runDirBase 'wdboot-pkg'
    $stagingPkgRoot = $pkgDir
    $staging = Package-Driver $wdSource $WdDriverId 'WdBoot' 'WdBoot' $wdModuleTag `
        $pkgDir 'real-wdboot-runner.elf' 'real-wdboot.manifest'
    $run = Join-Path $runDirBase 'wdboot'
    New-Item -ItemType Directory -Force -Path $run | Out-Null
    $stageInfo = Stage-BaseEsp $run $staging $true

    $cElf = Join-Path $run 'real-wdboot-control.elf'
    Build-Client 'kernel/user/windows_real_driver_control_test.c' $run $cElf @("-DTEST_DRIVER_ID=$($WdDriverId)ULL")
    Copy-Item -LiteralPath $cElf -Destination (Join-Path $stageInfo.Esp 'real-wdboot-control.elf') -Force

    $extra = @(
        "    module_path: boot():/$($staging.runner_file)",
        "    module_string: $($staging.module_tag)",
        "    module_path: boot():/$($staging.manifest_file)",
        "    module_string: $($staging.manifest_tag)",
        "    module_path: boot():/$($staging.module_image_source)",
        "    module_string: $($staging.module_image_tag)",
        '    module_path: boot():/real-wdboot-control.elf',
        '    module_string: user:windows-driver-stop-test'
    ) -join "`n"
    $paths = Write-EspAndEvidence $run $stageInfo $extra @($wdSource) @($cElf)
    # Boundary gate: WdBoot.sys links its import directory/strings inside the
    # INIT executable section VirtualSize (RVA 0x60a0). Linear DBT code-range
    # decode must reject non-code bytes fail-closed before DriverEntry.
    $markers = @(
        "driver-manager: accepted boot manifest manifest:$wdModuleTag (id $WdDriverId)",
        '[user:WdBoot] windows-driver-compat: Native PE guest rejected',
        '[user:WdBoot] windows driver runner exit status = 7',
        'M9-OK', 'M10 driver isolation active')
    $ordered = @(
        '[user:WdBoot] windows-driver-compat: Native PE guest rejected',
        '[user:WdBoot] windows driver runner exit status = 7')
    $bad = @('KERNEL PANIC', 'windows driver guest fault',
        '[user:WdBoot] windows-driver-compat: DriverEntry completed',
        'windows-driver-compat: orderly stop completed')
    Invoke-RealGate 'wdboot-boundary' $paths $markers $ordered $bad 'Windows WdBoot.sys PE fail-closed boundary QEMU PASS (DriverEntry NOT executed)'
}
