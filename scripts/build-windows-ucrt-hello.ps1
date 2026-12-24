param(
    [string]$OutputPath = 'build/windows-ucrtbase/hello.exe',
    [string]$Compiler = ''
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$source = 'tests/windows_ucrt_hello.c'
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$readobj = Join-Path $llvm 'llvm-readobj.exe'

if (-not $Compiler) {
    foreach ($candidate in @('C:\msys64\clang64\bin\cc.exe',
                             'C:\msys64\ucrt64\bin\gcc.exe',
                             'C:\msys64\ucrt64\bin\cc.exe')) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $Compiler = $candidate
            break
        }
    }
}
foreach ($required in @($Compiler, $readobj, $source)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required UCRT hello build input is missing: $required"
    }
}

$output = if ([IO.Path]::IsPathRooted($OutputPath)) {
    [IO.Path]::GetFullPath($OutputPath)
} else {
    [IO.Path]::GetFullPath((Join-Path (Get-Location) $OutputPath))
}
$outputDirectory = Split-Path -Parent $output
if ($outputDirectory) {
    New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null
}

& $Compiler '-O2' '-fno-builtin' $source '-o' $output
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$report = (& $readobj '--file-headers' '--coff-imports' $output) -join "`n"
$requiredDlls = @(
    'api-ms-win-crt-private-l1-1-0.dll',
    'api-ms-win-crt-stdio-l1-1-0.dll',
    'api-ms-win-crt-runtime-l1-1-0.dll',
    'api-ms-win-crt-locale-l1-1-0.dll',
    'api-ms-win-crt-heap-l1-1-0.dll',
    'api-ms-win-crt-string-l1-1-0.dll',
    'api-ms-win-crt-math-l1-1-0.dll',
    'api-ms-win-crt-environment-l1-1-0.dll',
    'api-ms-win-crt-utility-l1-1-0.dll',
    'api-ms-win-crt-convert-l1-1-0.dll',
    'KERNEL32.dll'
)
foreach ($dll in $requiredDlls) {
    if ($report -notmatch "(?m)^\s+Name: $([regex]::Escape($dll))\s*$") {
        throw "Expected UCRT import DLL is missing from hello.exe: $dll"
    }
}
if ($report -match '(?m)^\s+Name: (VCRUNTIME|MSVCP)' ) {
    throw 'hello.exe unexpectedly imports MSVC C++ runtime DLLs.'
}
Write-Output "Built real UCRT console executable: $output"
Write-Output "Imports the required UCRT API-set DLLs plus KERNEL32.dll."
