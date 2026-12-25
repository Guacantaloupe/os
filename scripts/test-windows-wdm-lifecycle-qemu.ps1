param(
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-wdm-lifecycle-qemu',
    [string]$RunnerPackage = 'build/windows-wdm-lifecycle-runner',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$KernelImage = '',
    [ValidateRange(60, 900)][int]$WaitSeconds = 360,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else {
        'C:\Program Files\LLVM\bin'
    }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [string]$ServiceName = 'KimiWdmLife',
    [int]$DriverId = 65030,
    [string]$DriverName = 'KimiWdmLife',
    [string]$ModuleTag = 'driver:windows-wdm-life',
    [switch]$SkipHostPreflight
)

# End-to-end OS evidence for the WDM lifecycle fixture. Uses QEMU booting this
# OS, an isolated x86-64 kernel (freshly built by default or supplied via
# -KernelImage), and a fresh DBT runner. Never executes the .sys via host kernel.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$libDir = ''
$packagePath = [IO.Path]::GetFullPath((Join-Path $root $RunnerPackage))
$clientConfig = 'config/driver-windows-wdm-lifecycle-client.json'
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$requiredInputs = @($base, $firmwarePath, $clientConfig, $linkerScript, $clang, $linker, $Qemu)
if ($KernelImage) {
    $requiredInputs += $KernelImage
} else {
    $libDir = (Resolve-Path -LiteralPath $LibraryDirectory).Path
    $requiredInputs += $libDir
}
foreach ($required in $requiredInputs) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required x86-64 WDM lifecycle test input is missing: $required"
    }
}

$runRoot = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $runRoot | Out-Null
$label = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss-fff')
$run = Join-Path $runRoot $label
$esp = Join-Path $run 'esp'
$serialLog = Join-Path $run 'serial.log'
$runLog = Join-Path $run 'run.log'
New-Item -ItemType Directory -Force -Path $run | Out-Null
$transcript = [System.Collections.Generic.List[string]]::new()

function Invoke-Logged([string]$name, [scriptblock]$block) {
    $savedEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $block 2>&1 | Tee-Object -Variable captured | Out-Host
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $savedEap
    }
    if ($code -ne 0) {
        throw "$name failed with exit code $code"
    }
}

if (-not $SkipHostPreflight) {
    Invoke-Logged 'host preflight' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File `
            'scripts/test-windows-wdm-lifecycle-host.ps1'
    }
}

if ($KernelImage) {
    $prebuiltSourcePath = (Resolve-Path -LiteralPath $KernelImage).Path
    $kernelImage = Join-Path $run 'supplied-kernel.elf'
    Copy-Item -LiteralPath $prebuiltSourcePath -Destination $kernelImage -Force
    Write-Output "Using supplied prebuilt kernel image: $kernelImage"
} else {
    $kernelDir = Join-Path $run 'kernel-build'
    Invoke-Logged 'isolated kernel build' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File `
            'scripts/build-x86_64-kernel-isolated.ps1' `
            -OutputDirectory $kernelDir -LibraryDirectory $libDir -LLVM $LLVM
    }
    $kernelImage = Join-Path $kernelDir 'kernel.elf'
}
if (-not (Test-Path -LiteralPath $kernelImage)) {
    throw "isolated kernel image missing: $kernelImage"
}

Invoke-Logged 'fixture build' {
    & powershell -NoProfile -ExecutionPolicy Bypass -File `
        'scripts/build-windows-wdm-lifecycle-fixture.ps1'
}
$fixture = Join-Path $root 'build/windows-wdm-lifecycle-fixture/wdm_lifecycle.sys'

New-Item -ItemType Directory -Force -Path $packagePath | Out-Null
Invoke-Logged 'runner packaging' {
    & python 'scripts/package-windows-driver-compat.py' $fixture `
        '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
        '--service-name' $ServiceName '--driver-id' "$DriverId" `
        '--driver-name' $DriverName '--module-tag' $ModuleTag `
        '--output' (Join-Path $packagePath 'wdm-lifecycle-runner.elf') `
        '--manifest-output' (Join-Path $packagePath 'wdm-lifecycle.manifest')
}
$stagingPath = Join-Path $packagePath 'wdm-lifecycle-runner.staging.json'
if (-not (Test-Path -LiteralPath $stagingPath)) {
    throw "packager staging file missing: $stagingPath"
}
$staging = Get-Content -LiteralPath $stagingPath -Raw | ConvertFrom-Json
$runner = Join-Path $packagePath $staging.runner_file
$driverManifest = Join-Path $packagePath $staging.manifest_file
$driverImage = Join-Path $packagePath $staging.module_image_source

function Build-Client([string]$source, [string]$outObject, [string]$outElf) {
    Invoke-Logged "client compile $source" {
        & $clang '--target=x86_64-unknown-none' '-std=c11' '-O2' '-g' `
            '-Wall' '-Wextra' '-Werror' '-ffreestanding' '-fno-stack-protector' `
            '-fno-pic' '-mcmodel=small' '-mno-red-zone' '-mstackrealign' `
            '-mno-mmx' '-mno-avx' '-nostdlib' '-Ikernel/include' `
            '-c' $source '-o' $outObject
    }
    Invoke-Logged "client link $source" {
        & $linker '-T' $linkerScript '-o' $outElf $outObject
    }
}

$dataObject = Join-Path $run 'lifecycle-client.o'
$dataElf = Join-Path $run 'windows-wdm-lifecycle-client.elf'
$dataManifest = Join-Path $run 'windows-wdm-lifecycle-client.manifest'
Build-Client 'kernel/user/windows_wdm_lifecycle_client.c' $dataObject $dataElf
Invoke-Logged 'data client manifest' {
    & node 'scripts/make-driver-manifest.js' $clientConfig $dataManifest
}
$clientConfigParsed = Get-Content -LiteralPath $clientConfig -Raw | ConvertFrom-Json

$controlObject = Join-Path $run 'lifecycle-control.o'
$controlElf = Join-Path $run 'windows-wdm-lifecycle-control.elf'
Build-Client 'kernel/user/windows_wdm_lifecycle_control_test.c' `
    $controlObject $controlElf

Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
Copy-Item -LiteralPath $kernelImage -Destination (Join-Path $esp 'kernel.elf') -Force
Copy-Item -LiteralPath $runner -Destination (Join-Path $esp $staging.runner_file) -Force
Copy-Item -LiteralPath $driverManifest -Destination (Join-Path $esp $staging.manifest_file) -Force
Copy-Item -LiteralPath $driverImage -Destination (Join-Path $esp $staging.module_image_source) -Force
Copy-Item -LiteralPath $dataElf -Destination (Join-Path $esp 'windows-wdm-lifecycle-client.elf') -Force
Copy-Item -LiteralPath $dataManifest -Destination (Join-Path $esp 'windows-wdm-lifecycle-client.manifest') -Force
Copy-Item -LiteralPath $controlElf -Destination (Join-Path $esp 'windows-wdm-lifecycle-control.elf') -Force

$config = Join-Path $esp 'limine.conf'
$text = [IO.File]::ReadAllText($config)
$template = [regex]::Replace(
    $text,
    '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)',
    '$1$2')
$extra = @(
    "    module_path: boot():/$($staging.runner_file)",
    "    module_string: $($staging.module_tag)",
    "    module_path: boot():/$($staging.manifest_file)",
    "    module_string: $($staging.manifest_tag)",
    "    module_path: boot():/$($staging.module_image_source)",
    "    module_string: $($staging.module_image_tag)",
    '    module_path: boot():/windows-wdm-lifecycle-client.elf',
    "    module_string: $($clientConfigParsed.image_module)",
    '    module_path: boot():/windows-wdm-lifecycle-client.manifest',
    "    module_string: manifest:$($clientConfigParsed.image_module)",
    '    module_path: boot():/windows-wdm-lifecycle-control.elf',
    '    module_string: user:windows-driver-stop-test'
) -join "`n"
$templatePath = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($templatePath,
    $template.TrimEnd() + "`n" + $extra + "`n", [Text.Encoding]::ASCII)
Invoke-Logged 'limine config' {
    & node 'scripts/make-limine-config.js' $templatePath $esp $config
}

$evidenceLines = [System.Collections.Generic.List[string]]::new()
$evidenceLines.Add("run directory: $run")
$evidenceLines.Add("git HEAD: $((git rev-parse HEAD) -join '')")
$evidenceLines.Add("compiler: $((& $clang --version) -join ' | ')")
$evidenceLines.Add('staged SHA-256:')
$hashFiles = @('kernel.elf', $staging.runner_file, $staging.manifest_file,
    $staging.module_image_source, 'windows-wdm-lifecycle-client.elf',
    'windows-wdm-lifecycle-client.manifest',
    'windows-wdm-lifecycle-control.elf', 'driver-control-service.elf')
foreach ($file in $hashFiles) {
    $p = Join-Path $esp $file
    $evidenceLines.Add("  $file : $((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant())")
}
$evidenceLines.Add("fixture SHA-256: $((Get-FileHash -LiteralPath $fixture -Algorithm SHA256).Hash.ToLowerInvariant())")
$evidenceLines.Add("DDK headers: C:\mingw64\x86_64-w64-mingw32\include\ddk")
$evidenceLines.Add("MinGW compiler: $((& 'C:\mingw64\bin\x86_64-w64-mingw32-gcc.exe' --version) -join ' | ')")
$evidenceLines | Set-Content -LiteralPath (Join-Path $run 'build-evidence.txt') -Encoding utf8

function Read-Shared([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open,
        [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}

$arguments = @(
    '-machine', 'q35', '-m', '1024', '-smp', '4', '-accel', 'tcg',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
    '-drive', "format=raw,file=fat:rw:$esp",
    '-serial', "file:$serialLog", '-serial', 'null', '-display', 'none',
    '-no-reboot', '-no-shutdown')
$evidenceLines.Add("qemu command: $Qemu $($arguments -join ' ')")
$evidenceLines | Set-Content -LiteralPath (Join-Path $run 'build-evidence.txt') -Encoding utf8

$process = Start-Process -FilePath $Qemu -ArgumentList $arguments `
    -PassThru -WindowStyle Hidden
$markers = @(
    "driver-manager: accepted boot manifest manifest:$ModuleTag (id $DriverId)",
    'driver-stop-test: launched with driver-control endpoint handle 0',
    'windows WDM lifecycle client: OPEN 1 PASS',
    'windows WDM lifecycle client: ECHO IOCTL PASS',
    'windows WDM lifecycle client: short IOCTL rejection PASS',
    'windows WDM lifecycle client: unknown IOCTL rejection PASS',
    'windows WDM lifecycle client: IOCTL PASS',
    'windows WDM lifecycle client: session left open',
    'windows WDM lifecycle client: old session invalidated',
    'windows WDM lifecycle client: restart IOCTL PASS',
    'windows WDM lifecycle client: PASS',
    'windows WDM lifecycle control test: STOP accepted',
    'windows WDM lifecycle control test: RESTART accepted',
    'windows WDM lifecycle control test: PASS',
    'windows-driver-compat: manager requested orderly stop',
    'windows-driver-compat: DriverUnload starting',
    'windows-driver-compat: DriverUnload completed',
    'windows-driver-compat: orderly stop completed',
    "started manifest $DriverId ($DriverName)",
    'M9-OK',
    'M10 driver isolation active')
$badPatterns = @(
    'KERNEL PANIC',
    'windows driver guest fault',
    'windows driver runner exit status = [1-9]',
    'windows WDM lifecycle client: FAIL',
    'windows WDM lifecycle control test: FAIL',
    'windows-driver-compat: orderly stop failed',
    "driver-manager: rejecting manifest module manifest:$ModuleTag",
    'windows-driver-compat: (DriverEntry execution failed|orderly stop failed|Native PE guest rejected|ABI profile rejected|DriverEntry could not start)')
$ordered = @(
    'windows WDM lifecycle client: session left open',
    "driver-manager: orderly stop requested for $DriverName (id $DriverId)",
    'windows-driver-compat: manager requested orderly stop',
    'windows-driver-compat: DriverUnload starting',
    'windows-driver-compat: DriverUnload completed',
    'windows-driver-compat: orderly stop completed',
    "driver-manager: started manifest $DriverId ($DriverName)",
    'windows WDM lifecycle client: restart IOCTL PASS',
    'windows WDM lifecycle client: PASS')

function Test-Gate([string]$logText, [ref]$badOut, [ref]$missingOut,
                   [ref]$orderErrorOut) {
    $badOut.Value = $false
    foreach ($pattern in $badPatterns) {
        if ($logText -match $pattern) { $badOut.Value = $true; break }
    }
    $missingOut.Value = @($markers | Where-Object { -not $logText.Contains($_) })
    $pos = -1
    $orderErr = ''
    foreach ($item in $ordered) {
        $next = $logText.IndexOf($item, [StringComparison]::Ordinal)
        if ($next -lt 0 -or $next -le $pos) {
            $orderErr = "missing or out of order: $item (index $next, previous $pos)"
            break
        }
        $pos = $next
    }
    $orderErrorOut.Value = $orderErr
    return (-not $badOut.Value -and $missingOut.Value.Count -eq 0 -and -not $orderErr)
}

$bad = $false
$missing = @()
$orderErr = ''
try {
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $text = Read-Shared $serialLog
        $ok = Test-Gate $text ([ref]$bad) ([ref]$missing) ([ref]$orderErr)
        if ($bad) { break }
        if ($ok) { break }
        if ($process.HasExited) { break }
    }
    Start-Sleep -Seconds 2
    $text = Read-Shared $serialLog
    [void](Test-Gate $text ([ref]$bad) ([ref]$missing) ([ref]$orderErr))

    $transcript.Add("run directory: $run")
    $transcript.Add("serial log: $serialLog")
    $transcript.Add("bad=$bad missing=$($missing.Count) orderErr=$orderErr")
    foreach ($m in $missing) { $transcript.Add("MISSING: $m") }
    if ($orderErr) { $transcript.Add("ORDER: $orderErr") }
    $lines = $text -split "`r?`n"
    $interesting = $lines | Where-Object {
        $_ -match 'wdm-life|WdmLife|lifecycle|windows-driver-compat:|driver-stop-test|DriverEntry|endpoint request service|orderly stop|DriverUnload|started manifest|driver-manager:.*(65030|65031)|M9-OK|M10 driver|PANIC|fault'
    }
    foreach ($line in $interesting) { $transcript.Add($line.TrimEnd()) }
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    $transcript | ForEach-Object { Write-Output $_ }
    if ($bad -or $missing.Count -ne 0 -or $orderErr) {
        throw 'x86-64 WDM lifecycle QEMU serial gate failed'
    }
    Write-Output 'Windows WDM lifecycle QEMU PASS'
    exit 0
} finally {
    if ($process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}
