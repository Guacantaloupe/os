$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    'tests/session_lock_test.c' 'kernel/user/session_lock.c' `
    'kernel/user/driver_compat_sha256.c' '-o' 'build/tests/session-lock-test.exe'
if ($LASTEXITCODE) { throw 'Session lock test compilation failed.' }
& 'build/tests/session-lock-test.exe'
if ($LASTEXITCODE) { throw 'Session lock test failed.' }
& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    'tests/session_credential_test.c' 'kernel/src/storage/session_credential.c' `
    '-o' 'build/tests/session-credential-test.exe'
if ($LASTEXITCODE) { throw 'Session credential test compilation failed.' }
& 'build/tests/session-credential-test.exe'
if ($LASTEXITCODE) { throw 'Session credential test failed.' }
