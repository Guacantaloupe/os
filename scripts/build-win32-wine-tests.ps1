param(
    [string]$OutputDirectory = 'build/win32-wine-tests',
    [string]$LLVM = $(if ($env:LLVM) { $env:LLVM } else { 'C:\Program Files\LLVM\bin' })
)

# Build the pinned minimal Win32 PE probes used by the Wine/WoW64 gate:
#   wine-console-x86_64.exe, wine-console-i386.exe,
#   wine-gui-x86_64.exe,     wine-gui-i386.exe,
#   wine-gl-x86_64.exe,      wine-gl-i386.exe
# The two GL probes exercise the Wine Wayland/EGL OpenGL path (WGL/opengl32).
#
# The probes have no CRT and no Windows SDK dependency. LLVM's clang, lld-link
# and llvm-dlltool are sufficient for both architectures, so building the
# i386 probes does not require a 32-bit MinGW-w64 compiler on this host.

$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
Set-Location $root
$output = if ([IO.Path]::IsPathRooted($OutputDirectory)) {
    [IO.Path]::GetFullPath($OutputDirectory)
} else {
    [IO.Path]::GetFullPath((Join-Path $root $OutputDirectory))
}
New-Item -ItemType Directory -Force -Path $output | Out-Null
$importOutput = Join-Path $output 'imports'
New-Item -ItemType Directory -Force -Path $importOutput | Out-Null
$objectOutput = Join-Path $output 'obj'
New-Item -ItemType Directory -Force -Path $objectOutput | Out-Null

$clang = Join-Path $LLVM 'clang.exe'
$linker = Join-Path $LLVM 'lld-link.exe'
$dlltool = Join-Path $LLVM 'llvm-dlltool.exe'
$readobj = Join-Path $LLVM 'llvm-readobj.exe'
foreach ($tool in @($clang, $linker, $dlltool, $readobj)) {
    if (-not (Test-Path -LiteralPath $tool -PathType Leaf)) {
        throw "LLVM tool not found: $tool. Set LLVM to the LLVM bin directory."
    }
}

function Invoke-Tool {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string[]]$Arguments,
        [Parameter(Mandatory = $true)][string]$What
    )
    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $Path @Arguments 2>&1 | ForEach-Object { Write-Output $_ }
    $result = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($result -ne 0) {
        throw "$What failed with exit code $result."
    }
}

$architectures = @(
    @{
        Id = 'x86'
        Target = 'i686-w64-windows-gnu'
        Machine = 'x86'
        MachineTag = 'IMAGE_FILE_MACHINE_I386'
        DefSuffix = '.x86.def'
    },
    @{
        Id = 'x64'
        Target = 'x86_64-w64-windows-gnu'
        Machine = 'x64'
        MachineTag = 'IMAGE_FILE_MACHINE_AMD64'
        DefSuffix = '.def'
    }
)

$imports = @(
    @{ Name = 'kernel32'; Dll = 'KERNEL32.dll'; Def = 'kernel32' },
    @{ Name = 'user32'; Dll = 'USER32.dll'; Def = 'user32' },
    @{ Name = 'gdi32'; Dll = 'GDI32.dll'; Def = 'gdi32' },
    @{ Name = 'opengl32'; Dll = 'OPENGL32.dll'; Def = 'opengl32' }
)

$importLibraries = @{}
foreach ($architecture in $architectures) {
    $importLibraries[$architecture.Id] = @()
    foreach ($import in $imports) {
        $defPath = Join-Path $root "tests/win32/imports/$($import.Def)$($architecture.DefSuffix)"
        if (-not (Test-Path -LiteralPath $defPath -PathType Leaf)) {
            throw "Import definition not found: $defPath"
        }
        $library = Join-Path $importOutput "$($import.Name)-$($architecture.Id).lib"
        Invoke-Tool -Path $dlltool -What "llvm-dlltool ($($import.Name), $($architecture.Id))" -Arguments @(
            '-m', $(if ($architecture.Id -eq 'x86') { 'i386' } else { 'i386:x86-64' }),
            '-k', '-d', $defPath, '-l', $library
        )
        $importLibraries[$architecture.Id] += $library
    }
}

$tests = @(
    @{
        Name = 'wine-console-x86_64.exe'
        Architecture = 'x64'
        Source = 'tests/win32/wine_console_test.c'
        Entry = 'wine_console_entry'
        Subsystem = 'console'
        ExpectedSubsystem = 'IMAGE_SUBSYSTEM_WINDOWS_CUI'
        ExpectedImports = @('KERNEL32.dll')
        ExpectedSymbols = @('ExitProcess', 'GetStdHandle', 'WriteFile')
    },
    @{
        Name = 'wine-console-i386.exe'
        Architecture = 'x86'
        Source = 'tests/win32/wine_console_test.c'
        Entry = 'wine_console_entry'
        Subsystem = 'console'
        ExpectedSubsystem = 'IMAGE_SUBSYSTEM_WINDOWS_CUI'
        ExpectedImports = @('KERNEL32.dll')
        ExpectedSymbols = @('ExitProcess', 'GetStdHandle', 'WriteFile')
    },
    @{
        Name = 'wine-gui-x86_64.exe'
        Architecture = 'x64'
        Source = 'tests/win32/wine_gui_test.c'
        Entry = 'wine_gui_entry'
        Subsystem = 'windows'
        ExpectedSubsystem = 'IMAGE_SUBSYSTEM_WINDOWS_GUI'
        ExpectedImports = @('KERNEL32.dll', 'USER32.dll')
        ExpectedSymbols = @('CreateWindowExA', 'ExitProcess', 'GetMessageA')
    },
    @{
        Name = 'wine-gui-i386.exe'
        Architecture = 'x86'
        Source = 'tests/win32/wine_gui_test.c'
        Entry = 'wine_gui_entry'
        Subsystem = 'windows'
        ExpectedSubsystem = 'IMAGE_SUBSYSTEM_WINDOWS_GUI'
        ExpectedImports = @('KERNEL32.dll', 'USER32.dll')
        ExpectedSymbols = @('CreateWindowExA', 'ExitProcess', 'GetMessageA')
    },
    @{
        Name = 'wine-gl-x86_64.exe'
        Architecture = 'x64'
        Source = 'tests/win32/wine_gl_test.c'
        Entry = 'wine_gl_entry'
        Subsystem = 'windows'
        ExpectedSubsystem = 'IMAGE_SUBSYSTEM_WINDOWS_GUI'
        ExpectedImports = @('KERNEL32.dll', 'USER32.dll', 'GDI32.dll', 'OPENGL32.dll')
        ExpectedSymbols = @('ChoosePixelFormat', 'SetPixelFormat', 'wglCreateContext', 'wglGetProcAddress', 'glGetString')
    },
    @{
        Name = 'wine-gl-i386.exe'
        Architecture = 'x86'
        Source = 'tests/win32/wine_gl_test.c'
        Entry = 'wine_gl_entry'
        Subsystem = 'windows'
        ExpectedSubsystem = 'IMAGE_SUBSYSTEM_WINDOWS_GUI'
        ExpectedImports = @('KERNEL32.dll', 'USER32.dll', 'GDI32.dll', 'OPENGL32.dll')
        ExpectedSymbols = @('ChoosePixelFormat', 'SetPixelFormat', 'wglCreateContext', 'wglGetProcAddress', 'glGetString')
    }
)

$manifestFiles = @()
foreach ($test in $tests) {
    $architecture = $architectures | Where-Object { $_.Id -eq $test.Architecture }
    $source = Join-Path $root $test.Source
    $object = Join-Path $objectOutput "$($test.Name).obj"
    $image = Join-Path $output $test.Name
    $compileLog = Join-Path $output "$($test.Name).compile.log"
    $linkLog = Join-Path $output "$($test.Name).link.log"

    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $clang "--target=$($architecture.Target)" -c `
        '-ffreestanding' '-fno-builtin' '-fno-stack-protector' `
        '-fno-asynchronous-unwind-tables' '-fno-unwind-tables' `
        '-mno-stack-arg-probe' '-O2' '-Wall' '-Wextra' '-Werror' `
        $source '-o' $object *> $compileLog
    $compileResult = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($compileResult -or -not (Test-Path -LiteralPath $object -PathType Leaf)) {
        Get-Content -LiteralPath $compileLog -Tail 30
        throw "Compile failed for $($test.Name)."
    }

    $linkArguments = @(
        '/nologo', "/machine:$($architecture.Machine)",
        "/subsystem:$($test.Subsystem)", "/entry:$($test.Entry)",
        '/nodefaultlib', '/opt:ref', '/opt:icf', '/incremental:no',
        '/Brepro',
        $object
    ) + $importLibraries[$test.Architecture] + @("/out:$image")
    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & $linker @linkArguments *> $linkLog
    $linkResult = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    if ($linkResult -or -not (Test-Path -LiteralPath $image -PathType Leaf)) {
        Get-Content -LiteralPath $linkLog -Tail 30
        throw "Link failed for $($test.Name)."
    }

    $headers = & $readobj --file-headers $image 2>&1 | Out-String
    $importDump = & $readobj --coff-imports $image 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) { throw "Could not inspect $($test.Name)." }
    if ($headers -notmatch [regex]::Escape($architecture.MachineTag)) {
        throw "$($test.Name) has the wrong PE machine type."
    }
    if ($headers -notmatch [regex]::Escape($test.ExpectedSubsystem)) {
        throw "$($test.Name) has the wrong PE subsystem."
    }
    foreach ($dll in $test.ExpectedImports) {
        if ($importDump -notmatch [regex]::Escape("Name: $dll")) {
            throw "$($test.Name) does not import $dll."
        }
    }
    $importedSymbols = @([regex]::Matches($importDump, 'Symbol: ([^\s]+)') | ForEach-Object { $_.Groups[1].Value })
    if ($importedSymbols.Count -eq 0) {
        throw "$($test.Name) has no parsed imports."
    }
    if ($architectures | Where-Object { $_.Id -eq $test.Architecture -and $_.Id -eq 'x86' }) {
        $decorated = @($importedSymbols | Where-Object { $_ -match '@\d+$' })
        if ($decorated.Count) {
            throw "$($test.Name) has decorated i386 import names: $($decorated -join ', ')."
        }
    }
    foreach ($symbol in $test.ExpectedSymbols) {
        if ($importedSymbols -notcontains $symbol) {
            throw "$($test.Name) does not import the undecorated symbol $symbol."
        }
    }

    $hash = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
    $manifestFiles += [ordered]@{
        name = $test.Name
        architecture = $test.Architecture
        peMachine = $architecture.MachineTag
        subsystem = $test.ExpectedSubsystem
        sha256 = $hash
        size = (Get-Item -LiteralPath $image).Length
        imports = $importedSymbols
        source = $test.Source
    }
    Write-Output "Built $($test.Name): $hash"
}

$compilerVersion = (& $clang --version 2>&1 | Select-Object -First 1).ToString()
$linkerVersion = (& $linker --version 2>&1 | Select-Object -First 1).ToString()
$manifest = [ordered]@{
    schemaVersion = 1
    kind = 'wine-wow64-minimal-pe-probes'
    compiler = $compilerVersion
    linker = $linkerVersion
    buildScript = 'scripts/build-win32-wine-tests.ps1'
    generatedUtc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    sourceFiles = @(
        [ordered]@{ path = 'tests/win32/wine_wow64_api.h'; sha256 = (Get-FileHash -LiteralPath 'tests/win32/wine_wow64_api.h' -Algorithm SHA256).Hash },
        [ordered]@{ path = 'tests/win32/wine_console_test.c'; sha256 = (Get-FileHash -LiteralPath 'tests/win32/wine_console_test.c' -Algorithm SHA256).Hash },
        [ordered]@{ path = 'tests/win32/wine_gui_test.c'; sha256 = (Get-FileHash -LiteralPath 'tests/win32/wine_gui_test.c' -Algorithm SHA256).Hash },
        [ordered]@{ path = 'tests/win32/wine_gl_test.c'; sha256 = (Get-FileHash -LiteralPath 'tests/win32/wine_gl_test.c' -Algorithm SHA256).Hash }
    )
    files = $manifestFiles
}
$manifestPath = Join-Path $output 'manifest.json'
$manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $manifestPath -Encoding ascii
Write-Output "Wrote $manifestPath"
Write-Output 'Win32 Wine/WoW64 probe build: PASS'
