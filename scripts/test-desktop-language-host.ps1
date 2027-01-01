$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
if (-not (Test-Path -LiteralPath 'build/ime-dicts/pinyin.dict')) {
    & ./scripts/build-ime-dictionaries.ps1
    if ($LASTEXITCODE) { throw 'IME dictionary build failed.' }
}
& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    '-Ikernel/include' '-Ikernel/user' 'tests/desktop_language_host_test.c' `
    '-o' 'build/tests/desktop-language-host-test.exe' '-lm'
if ($LASTEXITCODE) { throw 'Desktop language host test compilation failed.' }
& 'build/tests/desktop-language-host-test.exe'
if ($LASTEXITCODE) { throw 'Desktop language host tests failed.' }
& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    '-Ikernel/include' '-Ikernel/user' 'tests/desktop_ime_dictionary_test.c' `
    '-o' 'build/tests/desktop-ime-dictionary-test.exe' '-lm'
if ($LASTEXITCODE) { throw 'IME dictionary host test compilation failed.' }
& 'build/tests/desktop-ime-dictionary-test.exe'
if ($LASTEXITCODE) { throw 'IME dictionary host tests failed.' }
