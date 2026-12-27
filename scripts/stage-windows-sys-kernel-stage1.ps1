param(
    [string]$OutputDirectory = 'build/windows-sys-kernel-stage1',
    [string]$EspDirectory = ''
)

# Stage the synthetic Windows WDM fixture as a Limine boot module for the
# kernel-side stage-1 loader. It never starts QEMU. The kernel loader is built
# into the kernel by scripts/build-x86_64.ps1 (arch/x86_64 sources are
# globbed); the boot hook only runs when this module is present.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
Set-Location $root
$out = [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
New-Item -ItemType Directory -Force -Path $out | Out-Null
$moduleName = 'windows-sys-wdm-ioctl.sys'
$moduleTag = 'windows-sys:wdm-ioctl'

& powershell -NoProfile -ExecutionPolicy Bypass -File `
    'scripts/build-windows-wdm-ioctl-fixture.ps1' 2>&1 |
    Tee-Object -Variable fixtureBuild | Out-Host
if ($LASTEXITCODE -ne 0) { throw "WDM fixture build failed: $LASTEXITCODE" }
$fixture = Join-Path $root 'build/windows-wdm-ioctl-fixture/wdm_ioctl.sys'
if (-not (Test-Path -LiteralPath $fixture)) {
    throw "WDM fixture is missing: $fixture"
}
$modulePath = Join-Path $out $moduleName
Copy-Item -LiteralPath $fixture -Destination $modulePath -Force
$sha = (Get-FileHash -LiteralPath $modulePath -Algorithm SHA256).Hash.ToLowerInvariant()
$snippet = @(
    "module_path: boot():/$moduleName",
    "module_string: $moduleTag"
) -join "`n"
Set-Content -LiteralPath (Join-Path $out 'limine-module.conf') `
    -Value $snippet -Encoding ascii
$staging = [ordered]@{
    schema = 'os-windows-sys-kernel-stage1-v1'
    target_isa = 'x86_64'
    mode = 'kernel-ring0-stage1'
    module_file = $moduleName
    module_tag = $moduleTag
    sha256 = $sha
    kernel_loader = 'kernel/src/arch/x86_64/windows_sys_kernel_stage1.c'
    kernel_boot_hook = 'windows_sys_kernel_stage1_boot_selftest'
    module_mapping_arena = 'VMM_KERNEL_MODULE_BASE (shared with the kernel Linux .ko stage-1 loader)'
    boot_test = 'not run in this stage; QEMU is intentionally not started'
    limitations = @(
        'True Ring 0 execution has no DBT sandbox: a loaded .sys has full kernel privilege; use only trusted test images.',
        'No general NT I/O manager, object namespace, PnP, power, IRP queue, MDL/direct I/O, cancellation, threads/IRQL, WDF, DMA or interrupt integration.',
        'Only the three ntoskrnl imports used by the synthetic fixture are implemented; unnamed devices only; no HAL/LSA/WDF imports.',
        'Driver code must be integer-only: kernel callbacks run with -mgeneral-regs-only and no XMM save/restore; the fixture uses a no-SSE target pragma.',
        'No Windows GS-based per-CPU/thread state, no exception/SEH dispatch, no load-config/security-cookie or signature handling.',
        'Single-CPU boot test window; no general TLB shootdown/AP synchronization or reusable module virtual address space.'
    )
}
$objectHashes = [ordered]@{}
foreach ($name in @('windows_sys_kernel_stage1.o', 'vmm.o', 'main.o')) {
    $objectPath = Join-Path $out $name
    if (Test-Path -LiteralPath $objectPath) {
        $objectHashes[$name] = (Get-FileHash -LiteralPath $objectPath `
            -Algorithm SHA256).Hash.ToLowerInvariant()
    }
}
if ($objectHashes.Count) { $staging.kernel_objects = $objectHashes }
$staging | ConvertTo-Json -Depth 4 |
    Set-Content -LiteralPath (Join-Path $out 'staging.json') -Encoding utf8
$transcript = [System.Collections.Generic.List[string]]::new()
$transcript.Add("Staged kernel stage-1 module: $modulePath")
$transcript.Add("Module tag: $moduleTag")
$transcript.Add("SHA-256: $sha")

if ($EspDirectory) {
    $esp = (Resolve-Path -LiteralPath $EspDirectory).Path
    $config = Join-Path $esp 'limine.conf'
    if (-not (Test-Path -LiteralPath $config)) {
        throw "ESP limine.conf is missing: $config"
    }
    $text = [IO.File]::ReadAllText($config)
    if ($text -match [regex]::Escape("module_string: $moduleTag")) {
        throw "ESP already contains module tag $moduleTag"
    }
    if ([regex]::Matches($text, '(?m)^/').Count -ne 1 -or
        $text -notmatch '(?m)^/kernel\s*$') {
        throw 'ESP limine.conf must have exactly one top-level /kernel entry'
    }
    Copy-Item -LiteralPath $modulePath -Destination (Join-Path $esp $moduleName) -Force
    $template = [regex]::Replace(
        $text,
        '(?m)^([ \t]*(?:path|module_path|dtb_path):[ \t]*\S+)#[0-9a-f]{128}([ \t]*\r?$)',
        '$1$2')
    $templatePath = Join-Path $out 'limine-stage1-template.conf'
    [IO.File]::WriteAllText($templatePath,
        $template.TrimEnd() + "`n" + $snippet + "`n",
        [Text.Encoding]::ASCII)
    & node 'scripts/make-limine-config.js' $templatePath $esp $config
    if ($LASTEXITCODE -ne 0) { throw 'Limine module hash regeneration failed' }
    $transcript.Add("Staged into ESP: $esp")
}
$transcript | ForEach-Object { Write-Output $_ }
Write-Output "Staging metadata: $(Join-Path $out 'staging.json')"
Write-Output 'No QEMU process was started.'
