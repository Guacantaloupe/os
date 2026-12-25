param(
    [ValidateSet('All', 'positive', 'leak')][string]$Mode = 'All',
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-wdm-namespace-qemu',
    [string]$RunnerPackage = 'build/windows-wdm-ns-runner',
    [string]$LeakRunnerPackage = 'build/windows-wdm-ns-leak-runner',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$KernelImage = '',
    [ValidateRange(60, 900)][int]$WaitSeconds = 180,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [int]$DriverId = 65050,
    [string]$ServiceName = 'KimiWdmNs',
    [string]$DriverName = 'KimiWdmNs',
    [string]$ModuleTag = 'driver:windows-wdm-ns',
    [switch]$SkipHostPreflight
)

# OS-internal QEMU acceptance for WDM namespace/symbolic-link slice:
# - positive: DriverEntry self-checks, OPEN_NAMED by mixed-case link behind
#   unnamed chain head, IOCTL, negative name/length rejections, held session
#   auto-closed on manager STOP, DriverUnload deletes link+devices, restart and
#   post-restart OPEN_BY_NAME.
# - leak: fixture compiled with NAME_LEAK_UNLOAD omits IoDeleteSymbolicLink;
#   runner module_destroy must refuse with leak log + exit 43 and never log
#   "orderly stop completed". Uses stable -KernelImage if supplied.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$clientConfig = 'config/driver-windows-wdm-namespace-client.json'
$requiredInputs = @($base, $firmwarePath, $linkerScript, $clang, $linker, $Qemu, $clientConfig)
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

# Kernel image (fresh build by default, or supplied stable prebuilt image).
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
} else {
    Invoke-Logged 'fixture build' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-windows-wdm-namespace-fixture.ps1'
    }
}

function Build-NsClient([string]$source, [string]$outDir, [string]$outElf, [string]$extraFlag) {
    $obj = Join-Path $outDir ([IO.Path]::GetFileNameWithoutExtension($outElf) + '.o')
    $flags = @('--target=x86_64-unknown-none', '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror',
        '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-mcmodel=small', '-mno-red-zone',
        '-mstackrealign', '-mno-mmx', '-mno-avx', '-nostdlib', '-Ikernel/include')
    if ($extraFlag) { $flags += $extraFlag }
    $flags += @('-c', $source, '-o', $obj)
    Invoke-Logged "client compile $source ($extraFlag)" { & $clang @flags }
    Invoke-Logged "client link $outElf" { & $linker '-T' $linkerScript '-o' $outElf $obj }
}

function Stage-NsEsp([string]$run, [string]$pkgDir, [bool]$includeDataClient, [bool]$leakOnlyStop) {
    $esp = Join-Path $run 'esp'
    Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
    Copy-Item -LiteralPath $kernelSrc -Destination (Join-Path $esp 'kernel.elf') -Force

    $stagingFile = Get-ChildItem -LiteralPath $pkgDir -Filter '*.staging.json' | Select-Object -First 1
    if (-not $stagingFile) { throw "staging json missing in $pkgDir" }
    $staging = Get-Content -LiteralPath $stagingFile.FullName -Raw | ConvertFrom-Json
    foreach ($rel in @($staging.runner_file, $staging.manifest_file, $staging.module_image_source)) {
        Copy-Item -LiteralPath (Join-Path $pkgDir $rel) -Destination (Join-Path $esp $rel) -Force
    }

    if ($includeDataClient) {
        $dElf = Join-Path $run 'ns-client.elf'
        $dMan = Join-Path $run 'ns-client.manifest'
        Build-NsClient 'kernel/user/windows_wdm_namespace_client.c' $run $dElf ''
        Invoke-Logged 'data client manifest' { & node 'scripts/make-driver-manifest.js' $clientConfig $dMan }
        Copy-Item -LiteralPath $dElf -Destination (Join-Path $esp 'ns-client.elf') -Force
        Copy-Item -LiteralPath $dMan -Destination (Join-Path $esp 'ns-client.manifest') -Force
    }
    $cElf = Join-Path $run 'ns-control.elf'
    Build-NsClient 'kernel/user/windows_wdm_namespace_control_test.c' $run $cElf `
        $(if ($leakOnlyStop) { '-DNS_LEAK_ONLY_STOP=1' } else { '' })
    Copy-Item -LiteralPath $cElf -Destination (Join-Path $esp 'ns-control.elf') -Force

    $cfg = Join-Path $esp 'limine.conf'
    $tmpl = [regex]::Replace([IO.File]::ReadAllText($cfg),
        '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)', '$1$2')
    $extraLines = @(
        "    module_path: boot():/$($staging.runner_file)",
        "    module_string: $($staging.module_tag)",
        "    module_path: boot():/$($staging.manifest_file)",
        "    module_string: $($staging.manifest_tag)",
        "    module_path: boot():/$($staging.module_image_source)",
        "    module_string: $($staging.module_image_tag)"
    )
    if ($includeDataClient) {
        $cc = Get-Content -LiteralPath $clientConfig -Raw | ConvertFrom-Json
        $extraLines += @(
            '    module_path: boot():/ns-client.elf',
            "    module_string: $($cc.image_module)",
            '    module_path: boot():/ns-client.manifest',
            "    module_string: manifest:$($cc.image_module)"
        )
    }
    $extraLines += @(
        '    module_path: boot():/ns-control.elf',
        '    module_string: user:windows-driver-stop-test'
    )
    $tmplPath = Join-Path $run 'limine-template.conf'
    [IO.File]::WriteAllText($tmplPath, $tmpl.TrimEnd() + "`n" + ($extraLines -join "`n") + "`n", [Text.Encoding]::ASCII)
    Invoke-Logged 'limine config' { & node 'scripts/make-limine-config.js' $tmplPath $esp $cfg }

    $ev = @("git HEAD: $((git rev-parse HEAD) -join '')", "kernel src: $kernelSrc")
    foreach ($f in (Get-ChildItem -LiteralPath $esp -File | Where-Object { $_.Name -match 'ns-|ioctl|ns\.sys|driver-module-0000fe|kernel\.elf' } | Sort-Object Name)) {
        $ev += ("  " + $f.Name + " : " + (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash.ToLowerInvariant())
    }
    $ev | Set-Content -LiteralPath (Join-Path $run 'build-evidence.txt') -Encoding utf8
    return @{ Esp = $esp; Serial = (Join-Path $run 'serial.log'); RunLog = (Join-Path $run 'run.log'); RunDir = $run }
}

function Invoke-NsGate([string]$labelName, $paths, [string[]]$markers, [string[]]$ordered, [string[]]$badPatterns, [string]$passLine) {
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
                if ($next -lt 0 -or $next -le $pos) {
                    $orderErr = "missing or out of order: $item"
                    break
                }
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
        foreach ($l in ($t -split "`r?`n" | Where-Object { $_ -match 'namespace|ns-leak|KimiWdmNs|driver-module|DriverUnload|leaked at unload|orderly stop|exit status|started manifest|DriverEntry|M9-OK|M10|PANIC' })) {
            $lines.Add($l.TrimEnd())
        }
        $lines | Set-Content -LiteralPath $paths.RunLog -Encoding utf8
        $lines | ForEach-Object { Write-Output $_ }
        if ($bad -or $missing.Count -ne 0 -or $orderErr) {
            throw "WDM namespace QEMU gate failed: $labelName"
        }
        Write-Output $passLine
    } finally {
        if ($p -and -not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
    }
}

$runDirBase = Join-Path $runRoot $label
New-Item -ItemType Directory -Force -Path $runDirBase | Out-Null

if ($Mode -in @('All', 'positive')) {
    $pkg = Join-Path $root $RunnerPackage
    New-Item -ItemType Directory -Force -Path $pkg | Out-Null
    Invoke-Logged 'package positive runner' {
        & python 'scripts/package-windows-driver-compat.py' `
            (Join-Path $root 'build/windows-wdm-namespace-fixture/wdm_ns.sys') `
            '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
            '--service-name' $ServiceName '--driver-id' "$DriverId" `
            '--driver-name' $DriverName '--module-tag' $ModuleTag `
            '--output' (Join-Path $pkg 'wdm-ns-runner.elf') `
            '--manifest-output' (Join-Path $pkg 'wdm-ns.manifest')
    }
    $pPaths = Stage-NsEsp (Join-Path $runDirBase 'positive') $pkg $true $false
    $pMarkers = @(
        "driver-manager: accepted boot manifest manifest:$ModuleTag (id $DriverId)",
        'driver-stop-test: launched with driver-control endpoint handle 0',
        'windows WDM namespace test: OPEN_BY_NAME mixed-case PASS',
        'windows WDM namespace test: symlink IOCTL PASS',
        'windows WDM namespace test unknown link status = 3221225524',
        'windows WDM namespace test: unknown name rejected 3221225524 PASS',
        'windows WDM namespace test: invalid link name rejected PASS',
        'windows WDM namespace test: odd name bytes rejected PASS',
        'windows WDM namespace client: initial phase PASS',
        'windows WDM namespace client: session left open',
        'windows WDM namespace client: old session invalidated',
        'windows WDM namespace test: post-restart OPEN_BY_NAME PASS',
        'windows WDM namespace client: PASS',
        'windows WDM namespace control test: STOP accepted',
        'windows WDM namespace control test: RESTART accepted',
        'windows WDM namespace control test: PASS',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        'M9-OK', 'M10 driver isolation active')
    $pOrdered = @(
        'windows WDM namespace client: session left open',
        "driver-manager: orderly stop requested for $DriverName (id $DriverId)",
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: orderly stop completed',
        "driver-manager: started manifest $DriverId ($DriverName)",
        'windows WDM namespace test: post-restart OPEN_BY_NAME PASS',
        'windows WDM namespace client: PASS')
    $pBad = @('KERNEL PANIC', 'windows driver guest fault', 'windows driver runner exit status = [1-9]',
        'windows WDM namespace client: FAIL', 'windows WDM namespace control test: FAIL',
        'namespace links leaked at unload', 'windows-driver-compat: DriverEntry execution failed')
    Invoke-NsGate 'positive' $pPaths $pMarkers $pOrdered $pBad 'Windows WDM namespace QEMU positive PASS'
}

if ($Mode -in @('All', 'leak')) {
    $lpkg = Join-Path $root $LeakRunnerPackage
    New-Item -ItemType Directory -Force -Path $lpkg | Out-Null
    Invoke-Logged 'package leak runner' {
        & python 'scripts/package-windows-driver-compat.py' `
            (Join-Path $root 'build/windows-wdm-namespace-fixture/wdm_ns_leak.sys') `
            '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
            '--service-name' $ServiceName '--driver-id' "$DriverId" `
            '--driver-name' $DriverName '--module-tag' $ModuleTag `
            '--output' (Join-Path $lpkg 'wdm-ns-leak-runner.elf') `
            '--manifest-output' (Join-Path $lpkg 'wdm-ns-leak.manifest')
    }
    $lPaths = Stage-NsEsp (Join-Path $runDirBase 'leak') $lpkg $false $true
    $lMarkers = @(
        "driver-manager: accepted boot manifest manifest:$ModuleTag (id $DriverId)",
        'windows WDM namespace leak control: STOP accepted (no restart)',
        'windows-driver-compat: DriverEntry completed; guest isolated',
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: namespace links leaked at unload',
        'windows driver runner exit status = 43')
    $lOrdered = @(
        "driver-manager: orderly stop requested for $DriverName (id $DriverId)",
        'windows-driver-compat: DriverUnload starting',
        'windows-driver-compat: DriverUnload completed',
        'windows-driver-compat: namespace links leaked at unload',
        'windows driver runner exit status = 43')
    $lBad = @('KERNEL PANIC', 'windows driver guest fault',
        'windows WDM namespace control test: FAIL', 'windows-driver-compat: orderly stop completed')
    Invoke-NsGate 'leak' $lPaths $lMarkers $lOrdered $lBad 'Windows WDM namespace leak negative QEMU PASS'
}
