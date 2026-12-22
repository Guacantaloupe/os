$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' 'tests/desktop_notification_store_test.c' `
    '-o' 'build/tests/desktop-notification-store-test.exe'
if ($LASTEXITCODE) { throw 'Notification store test compilation failed.' }
& 'build/tests/desktop-notification-store-test.exe'
if ($LASTEXITCODE) { throw 'Notification store tests failed.' }
