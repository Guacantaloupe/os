$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-Wall' '-Wextra' '-Werror' `
    'tests/desktop_file_clipboard_test.c' 'kernel/user/desktop_file_clipboard.c' `
    '-o' 'build/tests/desktop-file-clipboard-test.exe'
if ($LASTEXITCODE) { throw 'Clipboard test compilation failed.' }
& 'build/tests/desktop-file-clipboard-test.exe'
if ($LASTEXITCODE) { throw 'Clipboard codec tests failed.' }
