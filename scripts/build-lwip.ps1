param(
    [Parameter(Mandatory = $true)][ValidateSet('x86_64', 'aarch64')][string]$Arch
)
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$archiver = Join-Path $llvm 'llvm-ar.exe'
$target = if ($Arch -eq 'x86_64') { 'x86_64-unknown-none' } else { 'aarch64-unknown-none' }
$out = "build/$Arch/lwip"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$flags = @("--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-Wno-unused-parameter', '-ffreestanding', '-fno-stack-protector',
    '-fno-pic', '-nostdlib', '-Ikernel/include', '-Ikernel/src/net/lwip/compat', '-Ikernel/src', '-Ikernel/src/net/lwip',
    '-Ikernel/src/net/lwip/arch', '-Ithird_party/lwip/src/include', '-c')
if ($Arch -eq 'x86_64') {
    $flags += @('-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse',
        '-mno-sse2', '-mno-avx', '-msoft-float', '-mgeneral-regs-only')
} else {
    $flags += @('-mcmodel=large', '-mgeneral-regs-only')
}
$sources = @(
    'src/core/init.c', 'src/core/def.c', 'src/core/dns.c',
    'src/core/inet_chksum.c', 'src/core/ip.c', 'src/core/mem.c',
    'src/core/memp.c', 'src/core/netif.c', 'src/core/pbuf.c',
    'src/core/raw.c', 'src/core/stats.c', 'src/core/sys.c',
    'src/core/altcp.c', 'src/core/altcp_alloc.c', 'src/core/altcp_tcp.c',
    'src/core/tcp.c', 'src/core/tcp_in.c', 'src/core/tcp_out.c',
    'src/core/timeouts.c', 'src/core/udp.c',
    'src/core/ipv4/acd.c', 'src/core/ipv4/autoip.c',
    'src/core/ipv4/dhcp.c', 'src/core/ipv4/etharp.c',
    'src/core/ipv4/icmp.c', 'src/core/ipv4/igmp.c',
    'src/core/ipv4/ip4_frag.c', 'src/core/ipv4/ip4.c',
    'src/core/ipv4/ip4_addr.c', 'src/netif/ethernet.c',
    'src/api/api_lib.c', 'src/api/api_msg.c', 'src/api/err.c',
    'src/api/netbuf.c', 'src/api/sockets.c',
    'src/api/tcpip.c'
)
$objects = @()
foreach ($source in $sources) {
    # Source basenames are unique in this selected set except ipv4/core names;
    # retain the full source path in the object filename to guarantee uniqueness.
    $objectName = ($source -replace '[^a-zA-Z0-9]', '_') + '.o'
    $object = Join-Path $out $objectName
    $fullSource = Join-Path 'third_party/lwip' $source
    & $clang @flags '-o' $object $fullSource
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $object
}
$portObject = Join-Path $out 'lwip_port.o'
$portFlags = @("--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-nostdlib',
    '-Ikernel/include', '-Ikernel/src', '-Ithird_party/lwip/src/include',
    '-Ikernel/src/net/lwip', '-Ikernel/src/net/lwip/arch',
    '-Ikernel/src/net/lwip/compat', '-c')
if ($Arch -eq 'x86_64') {
    $portFlags += @('-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse',
        '-mno-sse2', '-mno-avx', '-msoft-float', '-mgeneral-regs-only')
} else {
    $portFlags += @('-mcmodel=large', '-mgeneral-regs-only')
}
& $clang @portFlags '-o' $portObject 'kernel/src/net/lwip_port.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objects += $portObject
if ($Arch -eq 'x86_64') {
    $e1000Object = Join-Path $out 'e1000.o'
    & $clang @portFlags '-o' $e1000Object 'kernel/src/net/e1000.c'
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    $objects += $e1000Object
}
$sysArchObject = Join-Path $out 'lwip_sys_arch.o'
$sysArchFlags = @("--target=$target", '-std=c11', '-O2', '-Wall', '-Wextra',
    '-ffreestanding', '-fno-stack-protector', '-fno-pic', '-nostdlib',
    '-Ikernel/include', '-Ikernel/src', '-Ithird_party/lwip/src/include',
    '-Ikernel/src/net/lwip', '-Ikernel/src/net/lwip/arch', '-c')
if ($Arch -eq 'x86_64') {
    $sysArchFlags += @('-mcmodel=kernel', '-mno-red-zone', '-mno-mmx', '-mno-sse',
        '-mno-sse2', '-mno-avx', '-msoft-float', '-mgeneral-regs-only')
} else {
    $sysArchFlags += @('-mcmodel=large', '-mgeneral-regs-only')
}
& $clang @sysArchFlags '-o' $sysArchObject 'kernel/src/net/lwip/sys_arch.c'
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$objects += $sysArchObject
$archive = "build/$Arch/lwip.a"
if (Test-Path $archive) { Remove-Item -LiteralPath $archive }
& $archiver 'rcs' $archive @objects
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Output $archive
