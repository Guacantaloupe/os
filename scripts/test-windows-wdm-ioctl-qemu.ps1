param(
    [string]$BaseEsp = 'build/windows-null-qemu/esp-null',
    [string]$OutputDirectory = 'build/windows-wdm-ioctl-qemu',
    [string]$RunnerPackage = 'build/windows-wdm-ioctl-runner',
    [string]$Firmware = 'build/win32-ansi/ovmf.fd',
    [ValidateRange(60, 600)][int]$WaitSeconds = 240,
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else {
        'C:\Program Files\LLVM\bin'
    }),
    [string]$Qemu = 'C:\Program Files\qemu\qemu-system-x86_64.exe',
    [string]$ServiceName = 'WdmIoctl',
    [int]$DriverId = 65020,
    [string]$DriverName = 'WdmIoctl',
    [string]$ModuleTag = 'driver:windows-wdm-ioctl'
)

# End-to-end x86-64 QEMU acceptance for the OS-authored WDM test fixture.
# Builds the PE32+ Native .sys from Windows driver headers, packages the Ring 3
# DBT runner with the existing package-windows-driver-compat.py, builds the
# endpoint client, stages a copy of the boot tree, and gates deterministic
# serial markers only (no host Windows kernel runtime).
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$base = (Resolve-Path -LiteralPath $BaseEsp).Path
$firmwarePath = (Resolve-Path -LiteralPath $Firmware).Path
$packagePath = [IO.Path]::GetFullPath((Join-Path $root $RunnerPackage))
$clientSource = 'kernel/user/windows_wdm_ioctl_test.c'
$clientConfig = 'config/driver-windows-wdm-ioctl-test.json'
$linkerScript = 'kernel/user/user.ld'
$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'ld.lld.exe'
foreach ($required in @($base, $firmwarePath, $clientSource, $clientConfig,
                        $linkerScript, $clang, $linker, $Qemu)) {
    if (-not (Test-Path -LiteralPath $required)) {
        throw "Required x86-64 WDM IOCTL test input is missing: $required"
    }
}
foreach ($tool in @('scripts/build-windows-wdm-ioctl-fixture.ps1',
                    'scripts/package-windows-driver-compat.py',
                    'scripts/make-driver-manifest.js',
                    'scripts/make-limine-config.js')) {
    if (-not (Test-Path -LiteralPath $tool)) {
        throw "Required x86-64 WDM IOCTL test tool is missing: $tool"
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

& powershell -NoProfile -ExecutionPolicy Bypass -File `
    'scripts/build-windows-wdm-ioctl-fixture.ps1' 2>&1 |
    Tee-Object -Variable fixtureBuild | Out-Host
$transcript.Add("fixture build exit: $LASTEXITCODE")
if ($LASTEXITCODE -ne 0) {
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    throw 'WDM fixture build failed'
}
$fixture = Join-Path $root 'build/windows-wdm-ioctl-fixture/wdm_ioctl.sys'

New-Item -ItemType Directory -Force -Path $packagePath | Out-Null
$packageLog = Join-Path $run 'package.log'
& python 'scripts/package-windows-driver-compat.py' $fixture `
    '--target-isa' 'x86_64' '--target-nt-version' '10.0.26100.9974' `
    '--service-name' $ServiceName '--driver-id' "$DriverId" `
    '--driver-name' $DriverName '--module-tag' $ModuleTag `
    '--output' (Join-Path $packagePath 'wdm-ioctl-runner.elf') `
    '--manifest-output' (Join-Path $packagePath 'wdm-ioctl.manifest') `
    2>&1 | Tee-Object -FilePath $packageLog | Out-Host
$transcript.Add("package exit: $LASTEXITCODE")
if ($LASTEXITCODE -ne 0) {
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    throw 'Windows DBT runner packaging failed'
}
$stagingFile = Get-ChildItem -LiteralPath $packagePath `
    -Filter '*-runner.staging.json' -File | Select-Object -First 1
if (-not $stagingFile) {
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    throw 'No staging JSON produced by package-windows-driver-compat.py'
}
$staging = Get-Content -LiteralPath $stagingFile.FullName -Raw |
    ConvertFrom-Json
$runner = Join-Path $packagePath $staging.runner_file
$driverManifest = Join-Path $packagePath $staging.manifest_file
$driverImage = Join-Path $packagePath $staging.module_image_source
foreach ($required in @($runner, $driverManifest, $driverImage)) {
    if (-not (Test-Path -LiteralPath $required)) {
        $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
        throw "Packaged Windows driver input is missing: $required"
    }
}

$clientObject = Join-Path $run 'windows-wdm-ioctl-test.o'
$clientElf = Join-Path $run 'windows-wdm-ioctl-test.elf'
$clientManifest = Join-Path $run 'windows-wdm-ioctl-test.manifest'
& $clang '--target=x86_64-unknown-none' '-std=c11' '-O2' '-g' `
    '-Wall' '-Wextra' '-Werror' '-ffreestanding' '-fno-stack-protector' `
    '-fno-pic' '-mcmodel=small' '-mno-red-zone' '-mstackrealign' `
    '-mno-mmx' '-mno-avx' '-nostdlib' '-Ikernel/include' `
    '-c' $clientSource '-o' $clientObject 2>&1 |
    Tee-Object -Variable clientBuild | Out-Host
$transcript.Add("client compile exit: $LASTEXITCODE")
if ($LASTEXITCODE -ne 0) {
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    throw 'x86-64 WDM IOCTL client compilation failed'
}
& $linker '-T' $linkerScript '-o' $clientElf $clientObject 2>&1 |
    Tee-Object -Variable clientLink | Out-Host
$transcript.Add("client link exit: $LASTEXITCODE")
if ($LASTEXITCODE -ne 0) {
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    throw 'x86-64 WDM IOCTL client link failed'
}
& node 'scripts/make-driver-manifest.js' $clientConfig $clientManifest 2>&1 |
    Tee-Object -Variable clientManifestBuild | Out-Host
$transcript.Add("client manifest exit: $LASTEXITCODE")
if ($LASTEXITCODE -ne 0) {
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    throw 'x86-64 WDM IOCTL client manifest generation failed'
}
$clientConfigParsed = Get-Content -LiteralPath $clientConfig -Raw |
    ConvertFrom-Json

Copy-Item -LiteralPath $base -Destination $esp -Recurse -Force
Copy-Item -LiteralPath $runner -Destination (Join-Path $esp $staging.runner_file) -Force
Copy-Item -LiteralPath $driverManifest -Destination (Join-Path $esp $staging.manifest_file) -Force
Copy-Item -LiteralPath $driverImage -Destination (Join-Path $esp $staging.module_image_source) -Force
Copy-Item -LiteralPath $clientElf -Destination (Join-Path $esp 'windows-wdm-ioctl-test.elf') -Force
Copy-Item -LiteralPath $clientManifest -Destination (Join-Path $esp 'windows-wdm-ioctl-test.manifest') -Force

$config = Join-Path $esp 'limine.conf'
$text = [IO.File]::ReadAllText($config)
$template = [regex]::Replace(
    $text,
    '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)',
    '$1$2')
$extra = @(
    "module_path: boot():/$($staging.runner_file)",
    "module_string: $($staging.module_tag)",
    "module_path: boot():/$($staging.manifest_file)",
    "module_string: $($staging.manifest_tag)",
    "module_path: boot():/$($staging.module_image_source)",
    "module_string: $($staging.module_image_tag)",
    "module_path: boot():/windows-wdm-ioctl-test.elf",
    "module_string: $($clientConfigParsed.image_module)",
    "module_path: boot():/windows-wdm-ioctl-test.manifest",
    "module_string: manifest:$($clientConfigParsed.image_module)"
) -join "`n"
$templatePath = Join-Path $run 'limine-template.conf'
[IO.File]::WriteAllText($templatePath,
    $template.TrimEnd() + "`n" + $extra + "`n", [Text.Encoding]::ASCII)
& node 'scripts/make-limine-config.js' $templatePath $esp $config 2>&1 |
    Tee-Object -Variable limineBuild | Out-Host
$transcript.Add("limine config exit: $LASTEXITCODE")
if ($LASTEXITCODE -ne 0) {
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    throw 'x86-64 WDM IOCTL Limine hash generation failed'
}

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
    '-machine', 'q35', '-m', '512', '-smp', '4',
    '-drive', "if=pflash,format=raw,readonly=on,file=$firmwarePath",
    '-drive', "format=raw,file=fat:rw:$esp",
    '-serial', "file:$serialLog", '-serial', 'null', '-display', 'none',
    '-no-reboot', '-no-shutdown')
$process = Start-Process -FilePath $Qemu -ArgumentList $arguments `
    -PassThru -WindowStyle Hidden
$markers = @(
    "driver-manager: accepted boot manifest manifest:$ModuleTag (id $DriverId)",
    "driver-manager: accepted boot manifest manifest:$($clientConfigParsed.image_module) (id $($clientConfigParsed.id))",
    'windows driver cookie setup result = 0',
    'windows-driver-compat: DriverEntry completed; guest isolated',
    'windows-driver-compat: endpoint request service active',
    'windows WDM IOCTL endpoint test ioctl dispatch status = 0',
    'windows WDM IOCTL endpoint test ioctl io status = 0',
    'windows WDM IOCTL endpoint test ioctl information = 8',
    'windows WDM IOCTL endpoint test unknown dispatch status = 3221225488',
    'windows WDM IOCTL endpoint test unknown io status = 3221225488',
    'windows WDM IOCTL endpoint test unknown information = 0',
    'windows WDM IOCTL endpoint test close dispatch status = 0',
    'windows WDM IOCTL endpoint test close io status = 0',
    'windows WDM IOCTL endpoint test: PASS',
    'M9-OK',
    'M10 driver isolation active')
$badPatterns = @(
    'KERNEL PANIC',
    'windows driver guest fault',
    'windows driver runner exit status',
    'windows WDM IOCTL endpoint test: FAIL',
    "driver-manager: rejecting manifest module manifest:$ModuleTag",
    'windows-driver-compat: (DriverEntry execution failed|orderly stop failed|Native PE guest rejected|ABI profile rejected|DriverEntry could not start)')
$missing = [System.Collections.Generic.List[string]]::new()
$bad = $false
try {
    $deadline = (Get-Date).AddSeconds($WaitSeconds)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 1000
        $text = Read-Shared $serialLog
        foreach ($pattern in $badPatterns) {
            if ($text -match $pattern) { $bad = $true; break }
        }
        if ($bad) { break }
        $all = $true
        foreach ($marker in $markers) {
            if (-not $text.Contains($marker)) { $all = $false; break }
        }
        if ($all) { break }
        if ($process.HasExited) { break }
    }
    Start-Sleep -Seconds 2
    $text = Read-Shared $serialLog
    foreach ($pattern in $badPatterns) {
        if ($text -match $pattern) { $bad = $true }
    }
    foreach ($marker in $markers) {
        if (-not $text.Contains($marker)) { $missing.Add($marker) }
    }
    $transcript.Add("run directory: $run")
    $transcript.Add("serial log: $serialLog")
    $transcript.Add("bad=$bad")
    $transcript.Add("missing markers: $($missing.Count)")
    foreach ($marker in $missing) { $transcript.Add("MISSING: $marker") }
    $matching = ($text -split "`r?`n") | Where-Object {
        $_ -match 'driver-manager:.*(wdm-ioctl|WdmIoctl|win-wdm-ioctl)|windows-driver-compat:.*|windows WDM IOCTL endpoint test.*|M9-OK|M10 driver isolation active|KERNEL PANIC'
    } | Select-Object -Last 80
    foreach ($line in $matching) { $transcript.Add($line.Trim()) }
    $transcript | Set-Content -LiteralPath $runLog -Encoding utf8
    $transcript | ForEach-Object { Write-Output $_ }
    if ($bad -or $missing.Count -ne 0) {
        throw 'x86-64 WDM IOCTL QEMU serial gate failed'
    }
    Write-Output 'Windows WDM IOCTL QEMU PASS'
    exit 0
} finally {
    if ($process -and -not $process.HasExited) {
        Stop-Process -Id $process.Id -Force -ErrorAction SilentlyContinue
    }
}
