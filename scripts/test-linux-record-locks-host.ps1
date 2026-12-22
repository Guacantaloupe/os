$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$directory = 'build/linux-record-locks-host-test'
New-Item -ItemType Directory -Force $directory | Out-Null
$compiler = (Get-Command gcc -ErrorAction Stop).Source
& $compiler -std=c11 -O2 -Wall -Wextra -Werror tests/linux_record_locks_test.c `
    -o "$directory/test.exe"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& "$directory/test.exe"
exit $LASTEXITCODE
