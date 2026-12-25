param(
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-ioctl-access-qemu',
    [string]$RunnerPackage = 'build/windows-ioctl-access-runner',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [string]$LibraryDirectory = 'build/x86_64',
    [string]$KernelImage = '',
    [ValidateRange(60, 900)][int]$WaitSeconds = 360,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [string]$ServiceName = 'WdmIoctlAccess',
    [int]$DriverId = 65040,
    [string]$DriverName = 'WdmIoctlAccess',
    [string]$ModuleTag = 'driver:windows-ioctl-access',
    [switch]$SkipHostPreflight
)

# OS-internal QEMU acceptance for CTL_CODE Method/Access regression. By default
# compiles a fresh isolated kernel from this checkout (or uses -KernelImage when
# supplied), packages a fresh Ring 3 DBT runner, stages a private ESP, and gates
# deterministic serial markers only.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$libDir = ''
$packagePath = [IO.Path]::GetFullPath((Join-Path $root $RunnerPackage))
$clientConfig = 'config/driver-windows-ioctl-access-client.json'
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
$requiredInputs = @($base, $firmwarePath, $clientConfig, $linkerScript, $clang, $linker, $Qemu)
if ($KernelImage) { $requiredInputs += $KernelImage } else { $libDir = (Resolve-Path -LiteralPath $LibraryDirectory).Path; $requiredInputs += $libDir }
foreach ($required in $requiredInputs) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing required input: $required" }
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
    } finally { $ErrorActionPreference = $savedEap }
    if ($code -ne 0) { throw "$name failed with exit code $code" }
}

if (-not $SkipHostPreflight) {
    Invoke-Logged 'host preflight' {
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/test-windows-ioctl-access-host.ps1'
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
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-x86_64-kernel-isolated.ps1' `
            -OutputDirectory $kernelDir -LibraryDirectory $libDir -LLVM $LLVM
    }
    $kernelImage = Join-Path $kernelDir 'kernel.elf'
}

Invoke-Logged 'fixture build' {
    & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts/build-windows-ioctl-access-fixture.ps1'
}
$fixture = Join-Path $root 'build/windows-ioctl-access-fixture/ioctl_access.sys'

New-Item -ItemType Directory -Force -Path $packagePath | Out-Null
Invoke-Logged 'runner packaging' {
    & python 'scripts/package-windows-driver-compat.py' $fixture `
        '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
        '--service-name' $ServiceName '--driver-id' "$DriverId" `
        '--driver-name' $DriverName '--module-tag' $ModuleTag `
        '--output' (Join-Path $packagePath 'ioctl-access-runner.elf') `
        '--manifest-output' (Join-Path $packagePath 'ioctl-access.manifest')
}
$stagingPath = Join-Path $packagePath 'ioctl-access-runner.staging.json'
if (-not (Test-Path -LiteralPath $stagingPath)) { throw "staging file missing: $stagingPath" }
$staging = Get-Content -LiteralPath $stagingPath -Raw | ConvertFrom-Json

$clientObject = Join-Path $run 'ioctl-access-client.o'
$clientElf = Join-Path $run 'windows-ioctl-access-client.elf'
$clientManifest = Join-Path $run 'windows-ioctl-access-client.manifest'
Invoke-Logged 'client compile' {
    & $clang '--target=x86_64-unknown-none' '-std=c11' '-O2' '-g' '-Wall' '-Wextra' '-Werror' `
        '-ffreestanding' '-fno-stack-protector' '-fno-pic' '-mcmodel=small' '-mno-red-zone' `
        '-mstackrealign' '-mno-mmx' '-mno-avx' '-nostdlib' '-Ikernel/include' `
        '-c' 'kernel/user/windows_ioctl_access_client.c' '-o' $clientObject
}
Invoke-Logged 'client link' { & $linker '-T' $linkerScript '-o' $clientElf $clientObject }
Invoke-Logged 'client manifest' { & node 'scripts/make-driver-manifest.js' $clientConfig $clientManifest }
$clientConfigParsed = Get-Content -LiteralPath $clientConfig -Raw | ConvertFrom-Json

Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
Copy-Item -LiteralPath $kernelImage -Destination (Join-Path $esp 'kernel.elf') -Force
Copy-Item -LiteralPath (Join-Path $packagePath $staging.runner_file) -Destination (Join-Path $esp $staging.runner_file) -Force
Copy-Item -LiteralPath (Join-Path $packagePath $staging.manifest_file) -Destination (Join-Path $esp $staging.manifest_file) -Force
Copy-Item -LiteralPath (Join-Path $packagePath $staging.module_image_source) -Destination (Join-Path $esp $staging.module_image_source) -Force
Copy-Item -LiteralPath $clientElf -Destination (Join-Path $esp 'windows-ioctl-access-client.elf') -Force
Copy-Item -LiteralPath $clientManifest -Destination (Join-Path $esp 'windows-ioctl-access-client.manifest') -Force

$config = Join-Path $esp 'limine.conf'
$text = [IO.File]::ReadAllText($config)
$template = [regex]::Replace($text,
    '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)', '$1$2')
$extra = @(
    "    module_path: boot():/$($staging.runner_file)",
    "    module_string: $($staging.module_tag)",
    "    module_path: boot():/$($staging.manifest_file)",
    "    module_string: $($staging.manifest_tag)",
    "    module_path: boot():/$($staging.module_image_source)",
    "    module_string: $($staging.module_image_tag)",
    '    module_path: boot():/windows-ioctl-access-client.elf',
    "    module_string: $($clientConfigParsed.image_module)",
    '    module_path: boot():/windows-ioctl-access-client.manifest',
    "    module_string: manifest:$($clientConfigParsed.image_module)"
) -join "`n"
$templatePath = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($templatePath, $template.TrimEnd() + "`n" + $extra + "`n", [Text.Encoding]::ASCII)
Invoke-Logged 'limine config' { & node 'scripts/make-limine-config.js' $templatePath $esp $config }

$evidence = [System.Collections.Generic.List[string]]::new()
$evidence.Add("run directory: $run")
$evidence.Add("git HEAD: $((git rev-parse HEAD) -join '')")
$evidence.Add("clang version: $((& $clang --version) -join ' | ')")
$evidence.Add('staged SHA-256:')
foreach ($file in @('kernel.elf', $staging.runner_file, $staging.manifest_file,
                    $staging.module_image_source, 'windows-ioctl-access-client.elf',
                    'windows-ioctl-access-client.manifest')) {
    $p = Join-Path $esp $file
    $evidence.Add("  $file : $((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLowerInvariant())")
}
$evidence | Set-Content -LiteralPath (Join-Path $run 'build-evidence.txt') -Encoding utf8

function Read-Shared([string]$path) {
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    $stream = [IO.File]::Open($path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    try {
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8)
        try { return $reader.ReadToEnd() } finally { $reader.Dispose() }
    } finally { $stream.Dispose() }
}

$arguments = @('-machine', 'q35', '-m', '1024', '-smp', '4', '-accel', 'tcg',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
    '-drive', "format=raw,file=fat:rw:$esp",
    '-serial', "file:$serialLog", '-serial', 'null', '-display', 'none',
    '-no-reboot', '-no-shutdown')
$process = Start-Process -FilePath $Qemu -ArgumentList $arguments -PassThru -WindowStyle Hidden
$markers = @(
    "driver-manager: accepted boot manifest manifest:$ModuleTag (id $DriverId)",
    'windows-driver-compat: DriverEntry completed; guest isolated',
    'windows-driver-compat: endpoint request service active',
    'windows IOCTL access test: FILE_READ_ACCESS buffered IOCTL PASS',
    'windows IOCTL access test: FILE_WRITE_ACCESS buffered IOCTL PASS',
    'windows IOCTL access test: FILE_READ_WRITE_ACCESS buffered IOCTL PASS',
    'windows IOCTL access test: guest-reached unknown buffered IOCTL PASS',
    'windows IOCTL access test: METHOD_IN_DIRECT negative PASS',
    'windows IOCTL access test: METHOD_OUT_DIRECT negative PASS',
    'windows IOCTL access test: METHOD_NEITHER negative PASS',
    'windows IOCTL access test non-buffered rejected status = 3221225485',
    'windows IOCTL access test non-buffered rejected count = 6',
    'windows IOCTL access test non-stats count before rejects = 4',
    'windows IOCTL access test non-stats count after rejects = 4',
    'windows IOCTL access test: guest callback not entered on non-buffered PASS',
    'windows IOCTL access test: PASS',
    'M9-OK', 'M10 driver isolation active')
$badPatterns = @(
    'KERNEL PANIC', 'windows driver guest fault', 'windows driver runner exit status = [1-9]',
    'windows IOCTL access test: FAIL', 'windows-driver-compat: orderly stop failed',
    "driver-manager: rejecting manifest module manifest:$ModuleTag")
$ordered = @(
    'windows IOCTL access test: FILE_READ_ACCESS buffered IOCTL PASS',
    'windows IOCTL access test: FILE_WRITE_ACCESS buffered IOCTL PASS',
    'windows IOCTL access test: FILE_READ_WRITE_ACCESS buffered IOCTL PASS',
    'windows IOCTL access test: guest-reached unknown buffered IOCTL PASS',
    'windows IOCTL access test: METHOD_IN_DIRECT negative PASS',
    'windows IOCTL access test: METHOD_OUT_DIRECT negative PASS',
    'windows IOCTL access test: METHOD_NEITHER negative PASS',
    'windows IOCTL access test: guest callback not entered on non-buffered PASS',
    'windows IOCTL access test: PASS')

function Test-Gate([string]$logText, [ref]$badOut, [ref]$missingOut, [ref]$orderErrOut) {
    $badOut.Value = $false
    foreach ($pattern in $badPatterns) { if ($logText -match $pattern) { $badOut.Value = $true; break } }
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
    $orderErrOut.Value = $orderErr
    return (-not $badOut.Value -and $missingOut.Value.Count -eq 0 -and -not $orderErr)
}

$bad = $false
$missing = @()
$orderErr = ''
try {
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $t = Read-Shared $serialLog
        $ok = Test-Gate $t ([ref]$bad) ([ref]$missing) ([ref]$orderErr)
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
    foreach ($line in ($lines | Where-Object { $_ -match 'ioctl-access|IoctlAccess|IOCTL access test|DriverEntry|endpoint request service|M9-OK|M10 driver|PANIC|fault' })) {
        $transcript.Add($line.TrimEnd())
    }
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    $transcript | ForEach-Object { Write-Output $_ }
    if ($bad -or $missing.Count -ne 0 -or $orderErr) { throw 'IOCTL access QEMU serial gate failed' }
    Write-Output 'Windows IOCTL access QEMU PASS'
    exit 0
} finally {
    if ($process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}
