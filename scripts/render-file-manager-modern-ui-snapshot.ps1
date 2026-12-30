$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$compiler = (Get-Command gcc -ErrorAction Stop).Source
New-Item -ItemType Directory -Force -Path 'build/tests' | Out-Null
& $compiler '-std=c11' '-O2' '-Wall' '-Wextra' '-Werror' `
    '-Ikernel/include' 'tests/file_manager_modern_ui_snapshot.c' `
    '-o' 'build/tests/file-manager-modern-ui-snapshot.exe'
if ($LASTEXITCODE) { throw 'Modern File Manager snapshot compilation failed.' }
& 'build/tests/file-manager-modern-ui-snapshot.exe'
if ($LASTEXITCODE) { throw 'Modern File Manager snapshot generation failed.' }
& python '-c' "from PIL import Image; import glob
for path in glob.glob('build/tests/file-manager-modern-*.ppm'):
    Image.open(path).save(path[:-4] + '.png')
    print(path[:-4] + '.png')"
if ($LASTEXITCODE) { throw 'Modern File Manager snapshot conversion failed (Python Pillow is required).' }
