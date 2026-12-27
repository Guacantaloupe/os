param(
    [string]$OutputDirectory = 'build/linux-ko-kernel-stage1-stage',
    [string]$EspDirectory = '',
    [string]$KernelImage = '',
    [ValidateSet('synthetic', 'stock-nls')][string]$ModuleKind = 'synthetic',
    [string]$StockModule = 'build/linux-ko-kernel-stage1-stock/nls_iso8859-1.ko',
    [string]$ExpectedStockSha256 = '0001e53d1d957f94adcf9c51fa1ac5b6b4d6e088f549472248c772f06803568c'
)

# Stage a Linux 6.8 test module as a Limine boot module for the kernel-side
# stage-1 loader. It never starts QEMU. The kernel boot hook is compiled in
# only when OS_LINUX_KO_KERNEL_STAGE1=1 is passed to the x86-64 kernel build;
# a kernel built without that flag will ignore this module.

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $repoRoot
$out = [IO.Path]::GetFullPath((Join-Path $repoRoot $OutputDirectory))
New-Item -ItemType Directory -Force -Path $out | Out-Null

$imports = @()
$stockPackageSha = ''
$stockPackageMember = ''
if ($ModuleKind -eq 'stock-nls') {
    $moduleName = 'nls_iso8859-1.ko'
    $moduleTag = 'linux-ko:stock-nls-iso8859-1'
    $stockPath = [IO.Path]::GetFullPath((Join-Path $repoRoot $StockModule))
    if (-not (Test-Path -LiteralPath $stockPath -PathType Leaf)) {
        throw "Stock Ubuntu nls_iso8859-1.ko is missing: $stockPath (extract it from linux-modules-6.8.0-31-generic_6.8.0-31.31_amd64.deb)"
    }
    $stockHash = (Get-FileHash -LiteralPath $stockPath -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($stockHash -cne $ExpectedStockSha256.ToLowerInvariant()) {
        throw "Stock nls_iso8859-1.ko SHA-256 mismatch: $stockHash"
    }
    $modulePath = Join-Path $out $moduleName
    Copy-Item -LiteralPath $stockPath -Destination $modulePath -Force
    $imports = @('__fentry__', '__register_nls', '__x86_return_thunk', 'unregister_nls')
    $stockPackageSha = '3f17f2c279257eb50e40da44390bdf8272c440ca078831c348773d1314b5c2fe'
    $stockPackageMember = 'lib/modules/6.8.0-31-generic/kernel/fs/nls/nls_iso8859-1.ko.zst'
} else {
    $moduleName = 'linux_ko_kernel_probe.ko'
    $moduleTag = 'linux-ko:kernel-stage1'
    & (Join-Path $PSScriptRoot 'build-linux-header-ko.ps1') `
        -OutputDirectory (Join-Path $OutputDirectory 'module-build') `
        -Source 'tests/linux_ko_kernel_probe.c' `
        -ModuleName 'linux_ko_kernel_probe' -NoStackProtector
    $builtModule = Join-Path $OutputDirectory "module-build/$moduleName"
    if (-not (Test-Path -LiteralPath $builtModule)) {
        throw "Linux kernel test module was not produced: $builtModule"
    }
    $modulePath = Join-Path $out $moduleName
    Copy-Item -LiteralPath $builtModule -Destination $modulePath -Force
    $imports = @('_printk', '__x86_return_thunk')
}
$sha = (Get-FileHash -LiteralPath $modulePath -Algorithm SHA256).Hash.ToLowerInvariant()
$snippet = @(
    "    module_path: boot():/$moduleName",
    "    module_string: $moduleTag"
) -join "`n"
Set-Content -LiteralPath (Join-Path $out 'limine-module.conf') `
    -Value $snippet -Encoding ascii

$limitations = [System.Collections.Generic.List[string]]::new()
$limitations.Add('True Ring 0 execution has no DBT sandbox: a loaded .ko has full kernel privilege; use only trusted, built-in/boot-trusted test images.')
$limitations.Add('Stage 1 accepts exactly two module identities (linux_ko_kernel_probe and stock nls_iso8859_1); it is not a general Linux module loader or arbitrary .ko support.')
$limitations.Add('The stock nls_iso8859-1.ko is the decompressed member ' + $stockPackageMember + ' from Ubuntu linux-modules-6.8.0-31-generic_6.8.0-31.31_amd64.deb (package sha256 ' + $stockPackageSha + '). Only its module init/exit NLS registration path is exercised; charset conversion is not implemented.')
$limitations.Add('ABI shims are only _printk, __x86_return_thunk, __fentry__ (RET), __register_nls/unregister_nls (bounded opaque registry), and module_layout checks.')
$limitations.Add('Both supported modules are compiled without stack protection; __stack_chk_fail and a Linux GS stack canary are not provided.')
$limitations.Add('SHA-256 is not checked by the kernel loader; the boot module tag is trusted boot input. The host/staging scripts pin the stock image hash.')
$limitations.Add('No Linux kernel object model, scheduler, interrupt context, RCU, locking, memory model, module parameters, signatures or namespaces.')
$limitations.Add('The module runs in the current kernel context; a fault, hang, or corrupt write panics/corrupts the kernel. No isolation or quotas.')
$limitations.Add('Loader is single-CPU and runs before AP startup; no cross-CPU TLB shootdown, module address randomization, or page-table reclamation.')
$limitations.Add('If the kernel is not built with OS_LINUX_KO_KERNEL_STAGE1=1, the boot hook is absent and this module is ignored.')

$moduleLogicalName = if ($ModuleKind -eq 'stock-nls') {
    'nls_iso8859_1'
} else {
    'linux_ko_kernel_probe'
}
$staging = [ordered]@{
    schema = 'os-linux-ko-kernel-stage1-v2'
    target_isa = 'x86_64'
    mode = 'kernel-ring0-stage1'
    module_kind = $ModuleKind
    module_file = $moduleName
    module_tag = $moduleTag
    module_name = $moduleLogicalName
    sha256 = $sha
    imports = @($imports)
    kernel_loader = 'kernel/src/drivers/linux_ko_kernel_loader.c'
    kernel_abi = @(
        'kernel/src/drivers/linux_ko_kernel_abi.c',
        '_printk (CRC 0x122c3a7e; OS console adapter)',
        '__x86_return_thunk (CRC 0x5b8239ca; two-byte ret adapter)',
        '__fentry__ (CRC 0xbdfb6dbb; RET adapter, no ftrace)',
        '__register_nls (CRC 0x8ca5626b; bounded opaque registry)',
        'unregister_nls (CRC 0x4913f103; bounded opaque registry)',
        'module_layout (CRC 0xba863f72; version record check only)'
    )
    kernel_boot_hook = 'linux_ko_kernel_stage1_selftest'
    kernel_build_env = 'OS_LINUX_KO_KERNEL_STAGE1=1'
    boot_module_tag = $moduleTag
    boot_test = 'not run in this stage; QEMU is intentionally not started'
    limitations = @($limitations)
}
if ($ModuleKind -eq 'stock-nls') {
    $staging.stock_package_sha256 = $stockPackageSha
    $staging.stock_package_member = $stockPackageMember
}
if ($KernelImage) {
    $imagePath = [IO.Path]::GetFullPath($KernelImage)
    if (-not (Test-Path -LiteralPath $imagePath -PathType Leaf)) {
        throw "Kernel image is missing: $imagePath"
    }
    $staging.kernel_image = $imagePath
    $staging.kernel_image_sha256 = (Get-FileHash -LiteralPath $imagePath -Algorithm SHA256).Hash.ToLowerInvariant()
}
$staging | ConvertTo-Json -Depth 8 |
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
