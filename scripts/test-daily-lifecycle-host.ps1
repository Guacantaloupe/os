$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null

& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    'tests/user_account_test.c' 'kernel/src/storage/user_account.c' `
    '-o' 'build/tests/user-account-test.exe'
if ($LASTEXITCODE) { throw 'Single-user account host test compilation failed.' }
& 'build/tests/user-account-test.exe'
if ($LASTEXITCODE) { throw 'Single-user account host test failed.' }

& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    'tests/system_boot_test.c' `
    '-o' 'build/tests/system-boot-test.exe'
if ($LASTEXITCODE) { throw 'System boot state host test compilation failed.' }
& 'build/tests/system-boot-test.exe'
if ($LASTEXITCODE) { throw 'System boot state host test failed.' }

& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    'tests/system_update_test.c' 'kernel/user/system_update.c' `
    'kernel/user/driver_compat_sha256.c' `
    '-o' 'build/tests/system-update-test.exe'
if ($LASTEXITCODE) { throw 'System update host test compilation failed.' }
& 'build/tests/system-update-test.exe'
if ($LASTEXITCODE) { throw 'System update host test failed.' }

Write-Output 'Daily lifecycle host tests PASS'
