param(
    [string]$OutputDirectory = 'build/windows-ucrtbase',
    [string]$Kernel32ImportLibrary = ''
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$llvm = if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' }
$clang = Join-Path $llvm 'clang.exe'
$linker = Join-Path $llvm 'lld-link.exe'
$readobj = Join-Path $llvm 'llvm-readobj.exe'
$ucrtSource = 'kernel/user/windows_ucrtbase.c'
$stubSource = 'kernel/user/windows_apiset_stub.c'

$output = if ([IO.Path]::IsPathRooted($OutputDirectory)) {
    [IO.Path]::GetFullPath($OutputDirectory)
} else {
    [IO.Path]::GetFullPath((Join-Path (Get-Location) $OutputDirectory))
}
New-Item -ItemType Directory -Force -Path $output | Out-Null

if (-not $Kernel32ImportLibrary) {
    foreach ($candidate in @('build/x86_64/user/kernel32.lib',
                             'build/win32-api-test/kernel32.lib')) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            $Kernel32ImportLibrary = $candidate
            break
        }
    }
}
foreach ($required in @($clang, $linker, $readobj, $ucrtSource, $stubSource,
                        $Kernel32ImportLibrary)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Required UCRT build input is missing: $required"
    }
}

$ucrtObject = Join-Path $output 'ucrtbase.obj'
$ucrtDll = Join-Path $output 'ucrtbase.dll'
$ucrtLib = Join-Path $output 'ucrtbase.lib'
$stubObject = Join-Path $output 'apiset_stub.obj'
$apisetDirectory = Join-Path $output 'apiset'
New-Item -ItemType Directory -Force -Path $apisetDirectory | Out-Null

& $clang '--target=x86_64-pc-windows-msvc' '-std=c11' '-O2' `
    '-ffreestanding' '-fno-builtin' '-fno-stack-protector' `
    '-Wall' '-Wextra' '-Werror' '-c' $ucrtSource '-o' $ucrtObject
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $linker '/dll' '/noentry' '/nodefaultlib' '/machine:x64' `
    '/base:0x1E0000000' '/dynamicbase' "/implib:$ucrtLib" `
    "/out:$ucrtDll" $ucrtObject $Kernel32ImportLibrary
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $clang '--target=x86_64-pc-windows-msvc' '-ffreestanding' `
    '-fno-builtin' '-fno-stack-protector' '-c' $stubSource '-o' $stubObject
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Every API-set DLL is a small PE DLL with forward-only exports.  A stub
# .text section is needed because a forwarder-only PE image has no section
# for lld-link to emit; the stub is never imported or called.
$sets = @(
    @{ Name = 'api-ms-win-crt-private-l1-1-0'; Base = '0x200000000';
       Exports = @('__C_specific_handler', 'memcpy', 'memmove', 'memset',
                   'memcmp', 'memchr', 'strlen', 'strnlen', 'strcmp',
                   'strncmp', 'strcpy', 'strncpy', 'strcat', 'strncat',
                   'strchr', 'strrchr', 'strstr', 'strspn', 'strcspn',
                   'strpbrk', 'strtok', 'strerror', '_strdup', 'strdup',
                   '_wcsicmp', '_wcsnicmp',
                   'wcscat', 'wcschr', 'wcscmp', 'wcscpy', 'wcscspn',
                   'wcslen', 'wcsncat', 'wcsncmp', 'wcsncpy', 'wcsnlen',
                   'wcsrchr', 'wcsspn', 'wcsstr', 'wmemchr', 'wmemcmp',
                   'wmemcpy', 'wmemmove', 'wmemset') },
    @{ Name = 'api-ms-win-crt-stdio-l1-1-0'; Base = '0x201000000';
       Exports = @('__acrt_iob_func', '__p__commode', '__p__fmode',
                   '__stdio_common_vfprintf', '__stdio_common_vfwprintf',
                   '__stdio_common_vsprintf', '__stdio_common_vswprintf',
                   '_snwprintf', '_vsnwprintf', 'clearerr', 'fclose', 'feof',
                   'ferror', 'fflush', 'fgetc', 'fgets', 'fopen', 'fputc',
                   'fputs', 'fread', 'fseek', 'ftell', 'fwrite', 'puts',
                   'rewind', 'setvbuf', 'swprintf', 'vswprintf', 'fwprintf',
                   'vfwprintf', 'vwprintf', 'wprintf', 'fprintf', 'printf',
                   'snprintf', 'sprintf', 'vfprintf', 'vprintf', 'vsnprintf',
                   'vsprintf', 'fputwc', 'fputws', 'putchar', 'putwc',
                   'putwchar', 'fgetwc', 'fgetws', 'getc', 'getchar', 'getwc',
                   'getwchar', 'perror', 'fgetpos', 'fsetpos') },
    @{ Name = 'api-ms-win-crt-runtime-l1-1-0'; Base = '0x202000000';
       Exports = @('__p___argc', '__p___argv', '__p___wargv', '_cexit',
                   '_configure_narrow_argv', '_configure_wide_argv',
                   '_crt_atexit', '_crt_at_quick_exit', '_errno', '_exit',
                   '_get_errno', '_initialize_narrow_environment',
                   '_initialize_wide_environment', '_initterm', '_initterm_e',
                   '_set_app_type', '_set_errno', '_set_invalid_parameter_handler',
                   'abort', 'exit', 'signal', 'perror', 'strerror') },
    @{ Name = 'api-ms-win-crt-locale-l1-1-0'; Base = '0x203000000';
       Exports = @('___lc_codepage_func', '___mb_cur_max_func',
                   '_configthreadlocale', 'setlocale') },
    @{ Name = 'api-ms-win-crt-heap-l1-1-0'; Base = '0x204000000';
       Exports = @('_set_new_mode', 'calloc', 'free', 'malloc', 'realloc') },
    @{ Name = 'api-ms-win-crt-string-l1-1-0'; Base = '0x205000000';
       Exports = @('memcpy', 'memmove', 'memset', 'memcmp', 'memchr',
                   'strlen', 'strnlen', 'strcmp', 'strncmp', 'strcpy',
                   'strncpy', 'strcat', 'strncat', 'strchr', 'strrchr',
                   'strstr', 'strspn', 'strcspn', 'strpbrk', 'strtok',
                   'strerror', '_strdup', 'strdup', '_wcsicmp', '_wcsnicmp',
                   'wcscat', 'wcschr',
                   'wcscmp', 'wcscpy', 'wcscspn', 'wcslen', 'wcsncat',
                   'wcsncmp', 'wcsncpy', 'wcsnlen', 'wcsrchr', 'wcsspn',
                   'wcsstr', 'wmemchr', 'wmemcmp', 'wmemcpy', 'wmemmove',
                   'wmemset', '_wcsdup', 'wcsdup', '_wcslwr', '_wcsupr') },
    @{ Name = 'api-ms-win-crt-math-l1-1-0'; Base = '0x206000000';
       Exports = @('__setusermatherr') },
    @{ Name = 'api-ms-win-crt-environment-l1-1-0'; Base = '0x207000000';
       Exports = @('__p__environ', '__p__wenviron', 'getenv') },
    @{ Name = 'api-ms-win-crt-time-l1-1-0'; Base = '0x208000000';
       Exports = @('__daylight', '__timezone', '__tzname', '_tzset',
                   '_time64', 'clock', 'time', '_difftime64', '_gmtime64',
                   '_localtime64', '_mktime64', 'difftime', 'gmtime',
                   'localtime', 'mktime', 'asctime', '_ctime64', 'ctime',
                   'strftime') },
    @{ Name = 'api-ms-win-crt-utility-l1-1-0'; Base = '0x209000000';
       Exports = @('bsearch', 'qsort', 'rand', 'srand') },
    @{ Name = 'api-ms-win-crt-convert-l1-1-0'; Base = '0x20A000000';
       Exports = @('atof', 'atoi', 'atol', 'atoll', 'strtod', 'strtof',
                   'strtol', 'strtoll', 'strtoul', 'strtoull',
                   'wcstod', 'wcstof', 'wcstol', 'wcstoll', 'wcstoul',
                   'wcstoull', '_wtof', '_wtoi', '_wtoi64', '_wtol',
                   'mbtowc', 'mbstowcs', 'wctomb', 'wcstombs') },
    @{ Name = 'api-ms-win-crt-filesystem-l1-1-0'; Base = '0x20B000000';
       Exports = @('remove', 'rename') }
)

foreach ($set in $sets) {
    $def = Join-Path $apisetDirectory ($set.Name + '.def')
    $dll = Join-Path $apisetDirectory ($set.Name + '.dll')
    $lines = @("LIBRARY $($set.Name)", 'EXPORTS')
    foreach ($export in $set.Exports) {
        $lines += "    $export = ucrtbase.dll.$export"
    }
    Set-Content -LiteralPath $def -Value $lines -Encoding ASCII
    & $linker '/dll' '/noentry' '/nodefaultlib' '/machine:x64' `
        "/base:$($set.Base)" "/def:$def" "/out:$dll" $stubObject
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

$ucrtReport = (& $readobj '--file-headers' '--coff-exports' $ucrtDll) -join "`n"
$requiredExports = @(
    '__C_specific_handler', '__acrt_iob_func', '__daylight',
    '___lc_codepage_func', '___mb_cur_max_func', '__p___argc', '__p___argv', '__p___wargv', '__p__commode',
    '__p__environ', '__p__fmode', '__p__wenviron', '__setusermatherr',
    '__stdio_common_vfprintf', '__stdio_common_vfwprintf',
    '__stdio_common_vsprintf', '__stdio_common_vswprintf',
    '_snwprintf', '_vsnwprintf', 'swprintf', 'vswprintf', 'fwprintf',
    'vfwprintf', 'vwprintf', 'wprintf', 'fprintf', 'printf', 'snprintf',
    'sprintf', 'vfprintf', 'vprintf', 'vsnprintf', 'vsprintf', 'fputwc',
    'fputws', 'putchar', 'putwc', 'putwchar', 'fgetwc', 'fgetws', 'getc',
    'getchar', 'getwc', 'getwchar', 'strspn', 'strcspn', 'strpbrk',
    'strtok', 'strerror', 'perror', 'fgetpos',
    'fsetpos', '__timezone',
    '__tzname', '_cexit', '_configthreadlocale', '_configure_narrow_argv',
    '_configure_wide_argv', '_crt_at_quick_exit', '_crt_atexit', '_errno',
    '_get_errno', '_set_errno', '_exit',
    '_initialize_narrow_environment', '_initialize_wide_environment',
    '_initterm', '_initterm_e', '_set_app_type',
    '_set_invalid_parameter_handler', '_set_new_mode', '_tzset',
    'abort', 'atof', 'atoi', 'atol', 'atoll', 'bsearch', 'calloc', 'clearerr', 'exit',
    'fclose', 'feof',
    'ferror', 'fflush', 'fgetc', 'fgets', 'fopen', 'free', 'fputc', 'fputs',
    'fread', 'fseek', 'ftell', 'fwrite', 'malloc', 'memchr', 'memcmp',
    'memcpy', 'memmove', 'memset', 'puts', 'qsort', 'rand', 'srand',
    'realloc', '_strdup', 'strdup', 'remove', 'rename',
    'rewind', 'setvbuf', 'signal', 'strcat', 'strchr',
    '_time64', 'clock', 'getenv', 'setlocale', 'time', '_difftime64',
    '_gmtime64', '_localtime64', '_mktime64', 'difftime', 'gmtime',
    'localtime', 'mktime', 'asctime', '_ctime64', 'ctime', 'strftime',
    'strcmp', 'strcpy', 'strlen', 'strncat', 'strncmp', 'strncpy', 'strnlen',
    'strrchr', 'strstr', 'strtod', 'strtof', 'strtol', 'strtoll', 'strtoul',
    'strtoull', 'wcstod', 'wcstof', 'wcstol', 'wcstoll', 'wcstoul',
    'wcstoull', '_wtof', '_wtoi', '_wtoi64', '_wtol', 'mbtowc', 'mbstowcs',
    'wctomb', 'wcstombs', '_wcsicmp',
    '_wcsnicmp', '_wcsdup', 'wcsdup', '_wcslwr', '_wcsupr', 'wcscat',
    'wcschr', 'wcscmp',
    'wcscpy', 'wcscspn', 'wcslen', 'wcsncat', 'wcsncmp', 'wcsncpy',
    'wcsnlen', 'wcsrchr', 'wcsspn', 'wcsstr', 'wmemchr', 'wmemcmp',
    'wmemcpy', 'wmemmove', 'wmemset'
)
if ($ucrtReport -notmatch '(?m)^Format: COFF-x86-64\s*$' -or
    $ucrtReport -notmatch 'IMAGE_FILE_DLL') {
    throw "ucrtbase.dll is not an AMD64 PE DLL: $ucrtDll"
}
foreach ($export in $requiredExports) {
    if ($ucrtReport -notmatch
        "(?m)^\s+Name: $([regex]::Escape($export))\s*$") {
        throw "Expected ucrtbase export is missing: $export"
    }
}

foreach ($set in $sets) {
    $dll = Join-Path $apisetDirectory ($set.Name + '.dll')
    $report = (& $readobj '--coff-exports' $dll) -join "`n"
    foreach ($export in $set.Exports) {
        if ($report -notmatch
            "(?m)^\s+ForwardedTo: ucrtbase\.dll\.$([regex]::Escape($export))\s*$") {
            throw "API-set forwarder is missing from $($set.Name): $export"
        }
    }
}

Write-Output "Built AMD64 ucrtbase.dll with $($requiredExports.Count) exports: $ucrtDll"
Write-Output "Built $($sets.Count) UCRT API-set forwarder DLLs under: $apisetDirectory"
Write-Output 'Boot module tags: windows:ucrtbase plus windows:<api-set basename> for each DLL.'
