param(
    [string]$Gate = 'all',
    [switch]$List,
    [switch]$DryRun,
    [switch]$ContinueOnFailure
)

$ErrorActionPreference = 'Stop'
$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$configPath = Join-Path $repoRoot 'config/validation-gates.json'
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
$regexOptions = [System.Text.RegularExpressions.RegexOptions]::IgnoreCase -bor
    [System.Text.RegularExpressions.RegexOptions]::Multiline

function Write-Utf8File {
    param(
        [string]$Path,
        [string]$Content
    )
    $directory = Split-Path -Parent $Path
    if ($directory) {
        New-Item -ItemType Directory -Force -Path $directory | Out-Null
    }
    [IO.File]::WriteAllText($Path, $Content, $utf8NoBom)
}

function Get-OptionValue {
    param(
        $Object,
        [string]$Name,
        $Default = $null
    )
    if ($null -eq $Object) { return $Default }
    $property = $Object.PSObject.Properties[$Name]
    if ($null -eq $property) { return $Default }
    return $property.Value
}

function Get-GitInfo {
    $info = [ordered]@{
        commit = ''
        dirty = $false
    }
    try {
        $commit = & git -C $repoRoot rev-parse HEAD 2>$null
        if ($LASTEXITCODE -eq 0) {
            $info.commit = (($commit | Out-String).Trim())
        }
        $status = & git -C $repoRoot status --porcelain 2>$null
        if ($LASTEXITCODE -eq 0 -and (($status | Out-String).Trim()).Length -gt 0) {
            $info.dirty = $true
        }
    } catch {
        # A source archive without .git still runs gates; evidence simply has no commit.
    }
    return [pscustomobject]$info
}

function Get-StepArray {
    param($Object, [string]$Name)
    $value = Get-OptionValue $Object $Name @()
    $result = @()
    if ($null -ne $value) {
        $result = @($value)
    }
    return ,$result
}

function Format-CommandLine {
    param([string[]]$Command)
    return (($Command | ForEach-Object { [string]$_ }) -join ' ')
}

function Invoke-GateStep {
    param(
        [string]$GateId,
        [string]$Phase,
        [int]$Ordinal,
        [string]$Label,
        [int]$RunNumber,
        [string]$StepName,
        [string[]]$Command,
        [string]$WorkingDirectory,
        [string[]]$RequiredMarkers,
        [string]$LogDirectory
    )

    if ($null -eq $Command -or $Command.Count -eq 0) {
        throw "Gate $GateId step $StepName has an empty command."
    }

    $safeName = ($StepName -replace '[^A-Za-z0-9._-]', '_')
    if (-not $safeName) { $safeName = 'step' }
    $logPath = Join-Path $LogDirectory ("{0:D2}-{1}-{2}.log" -f $Ordinal, $Label, $safeName)

    $workDir = $repoRoot
    if ($WorkingDirectory) {
        if ([IO.Path]::IsPathRooted($WorkingDirectory)) {
            $workDir = [IO.Path]::GetFullPath($WorkingDirectory)
        } else {
            $workDir = [IO.Path]::GetFullPath((Join-Path $repoRoot $WorkingDirectory))
        }
    }
    if (-not (Test-Path -LiteralPath $workDir -PathType Container)) {
        throw "Gate $GateId step $StepName has missing working directory: $workDir"
    }

    $exe = [string]$Command[0]
    $argList = @()
    for ($i = 1; $i -lt $Command.Count; $i++) {
        $argList += [string]$Command[$i]
    }

    $matchingMarkers = @()
    if ($null -ne $RequiredMarkers) {
        $matchingMarkers = @($RequiredMarkers | Where-Object { $_ -and ([string]$_).Length -gt 0 })
    }

    Write-Host ("[{0}] {1} {2}: {3}" -f $GateId, $Label, $StepName, (Format-CommandLine $Command))

    $startedAt = Get-Date
    $exitCode = 127
    $invocationError = ''
    # Native commands may emit warnings on stderr. With Stop, PowerShell 5.1
    # turns the first warning into a terminating error and can leave the child
    # process running. Keep the child's exit code authoritative instead.
    $previousErrorActionPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    Push-Location -LiteralPath $workDir
    try {
        & $exe @argList *> $logPath
        $exitCode = $LASTEXITCODE
        if ($null -eq $exitCode) { $exitCode = 0 }
    } catch {
        $exitCode = 127
        $invocationError = $_.Exception.Message
        try {
            "command invocation failed: $invocationError" | Out-File -LiteralPath $logPath -Append -Encoding ascii
        } catch {
            Write-Host ("  unable to write invocation log: {0}" -f $_.Exception.Message)
        }
    } finally {
        Pop-Location
        $ErrorActionPreference = $previousErrorActionPreference
    }
    $durationSeconds = ((Get-Date) - $startedAt).TotalSeconds

    $missingMarkers = @()
    if ($exitCode -eq 0 -and $matchingMarkers.Count -gt 0) {
        $logText = ''
        try {
            if (Test-Path -LiteralPath $logPath -PathType Leaf) {
                $logText = [string](Get-Content -LiteralPath $logPath -Raw -ErrorAction SilentlyContinue)
            }
        } catch {
            $logText = ''
        }
        foreach ($marker in $matchingMarkers) {
            $matched = $false
            try {
                $matched = [regex]::IsMatch($logText, [string]$marker, $regexOptions)
            } catch {
                $matched = $false
            }
            if (-not $matched) {
                $missingMarkers += [string]$marker
            }
        }
    }

    $passed = ($exitCode -eq 0 -and $missingMarkers.Count -eq 0)
    $status = if ($passed) { 'PASS' } else { 'FAIL' }
    Write-Host ("  {0} (exit={1}, {2:N2}s)" -f $status, $exitCode, $durationSeconds)
    if ($missingMarkers.Count -gt 0) {
        Write-Host ("  missing markers: {0}" -f ($missingMarkers -join ' | '))
    }
    if (-not $passed) {
        Write-Host ("  log: {0}" -f $logPath)
        if (Test-Path -LiteralPath $logPath -PathType Leaf) {
            $tail = @(Get-Content -LiteralPath $logPath -Tail 20 -ErrorAction SilentlyContinue)
            foreach ($line in $tail) {
                Write-Host ("    {0}" -f $line)
            }
        }
    }

    return [pscustomobject]@{
        phase = $Phase
        run = $RunNumber
        step = $StepName
        ordinal = $Ordinal
        command = $Command
        exitCode = $exitCode
        passed = $passed
        requiredMarkers = $matchingMarkers
        missingMarkers = @($missingMarkers)
        durationSeconds = [math]::Round($durationSeconds, 3)
        log = $logPath
        invocationError = $invocationError
    }
}

function Get-SelectedGates {
    param([string]$Selection)
    if ($Selection -eq 'all') { return ,@($gates) }
    $ids = @($Selection -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    if ($ids.Count -eq 0) { throw 'No gate selected.' }
    $selected = @()
    foreach ($id in $ids) {
        $match = @($gates | Where-Object { $_.id -ceq $id })
        if ($match.Count -eq 0) { throw "Unknown gate: $id" }
        $selected += $match[0]
    }
    return ,$selected
}

if (-not (Test-Path -LiteralPath $configPath -PathType Leaf)) {
    throw "Missing gate configuration: $configPath"
}
$config = Get-Content -LiteralPath $configPath -Raw | ConvertFrom-Json
if ($config.schemaVersion -ne 1) {
    throw "Unsupported validation-gates schemaVersion: $($config.schemaVersion)"
}
$gates = @(Get-OptionValue $config 'gates' @())
if ($gates.Count -eq 0) {
    throw 'No gates configured.'
}

if ($List) {
    foreach ($gateConfig in $gates) {
        $arch = @((Get-OptionValue $gateConfig 'architectures' @())) -join ','
        $runs = Get-OptionValue $gateConfig 'runs' 1
        $setupCount = (Get-StepArray $gateConfig 'setup').Count
        $stepCount = (Get-StepArray $gateConfig 'steps').Count
        Write-Host ("{0} [{1}] arch={2} runs={3} setup={4} steps={5}" -f $gateConfig.id, $gateConfig.phase, $arch, $runs, $setupCount, $stepCount)
        if ($gateConfig.description) {
            Write-Host ("  {0}" -f $gateConfig.description)
        }
    }
    exit 0
}

$selectedGates = Get-SelectedGates $Gate

if ($DryRun) {
    foreach ($gateConfig in $selectedGates) {
        $runs = Get-OptionValue $gateConfig 'runs' 1
        $setupSteps = Get-StepArray $gateConfig 'setup'
        $testSteps = Get-StepArray $gateConfig 'steps'
        Write-Host ("GATE {0} (phase {1}, runs {2})" -f $gateConfig.id, $gateConfig.phase, $runs)
        $ordinal = 0
        foreach ($step in $setupSteps) {
            $ordinal++
            $name = [string](Get-OptionValue $step 'name' ("setup-{0}" -f $ordinal))
            $command = [string[]]@(Get-OptionValue $step 'command' @())
            Write-Host ("  setup {0}: {1}" -f $name, (Format-CommandLine $command))
        }
        for ($run = 1; $run -le [int]$runs; $run++) {
            $ordinal = 0
            foreach ($step in $testSteps) {
                $ordinal++
                $name = [string](Get-OptionValue $step 'name' ("step-{0}" -f $ordinal))
                $command = [string[]]@(Get-OptionValue $step 'command' @())
                Write-Host ("  run {0} {1}: {2}" -f $run, $name, (Format-CommandLine $command))
            }
        }
    }
    exit 0
}

Set-Location -LiteralPath $repoRoot
$gitInfo = Get-GitInfo
$stamp = [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss')
$overallPassed = $true
$summaryPaths = @()

foreach ($gateConfig in $selectedGates) {
    $gateId = [string]$gateConfig.id
    $gatePhase = [string](Get-OptionValue $gateConfig 'phase' '')
    $gateDescription = [string](Get-OptionValue $gateConfig 'description' '')
    $gateArchitectures = @((Get-OptionValue $gateConfig 'architectures' @()))
    $gateRunsValue = Get-OptionValue $gateConfig 'runs' 1
    $gateRuns = 1
    if ($null -ne $gateRunsValue) { $gateRuns = [int]$gateRunsValue }
    if ($gateRuns -lt 1) { throw "Gate $gateId has invalid runs value." }

    $setupSteps = Get-StepArray $gateConfig 'setup'
    $testSteps = Get-StepArray $gateConfig 'steps'
    if ($testSteps.Count -eq 0) { throw "Gate $gateId has no test steps." }

    $gateDirectory = Join-Path (Join-Path (Join-Path $repoRoot 'build/validation') $gateId) $stamp
    New-Item -ItemType Directory -Force -Path $gateDirectory | Out-Null

    $gateStartedAt = [DateTime]::UtcNow
    $gatePassed = $true
    $stepResults = New-Object System.Collections.ArrayList

    $ordinal = 0
    foreach ($step in $setupSteps) {
        if (-not $gatePassed) { break }
        $ordinal++
        $stepName = [string](Get-OptionValue $step 'name' ("setup-{0}" -f $ordinal))
        $stepCommand = [string[]]@(Get-OptionValue $step 'command' @())
        $stepWorkDir = [string](Get-OptionValue $step 'workingDirectory' '')
        $stepMarkers = Get-StepArray $step 'requiredMarkers'
        $result = Invoke-GateStep -GateId $gateId -Phase 'setup' -Ordinal $ordinal -Label 'setup' -RunNumber 0 -StepName $stepName -Command $stepCommand -WorkingDirectory $stepWorkDir -RequiredMarkers $stepMarkers -LogDirectory $gateDirectory
        [void]$stepResults.Add($result)
        if (-not $result.passed) { $gatePassed = $false }
    }

    if ($gatePassed) {
        for ($run = 1; $run -le $gateRuns -and $gatePassed; $run++) {
            $ordinal = 0
            foreach ($step in $testSteps) {
                $ordinal++
                $stepName = [string](Get-OptionValue $step 'name' ("step-{0}" -f $ordinal))
                $stepCommand = [string[]]@(Get-OptionValue $step 'command' @())
                $stepWorkDir = [string](Get-OptionValue $step 'workingDirectory' '')
                $stepMarkers = Get-StepArray $step 'requiredMarkers'
                $result = Invoke-GateStep -GateId $gateId -Phase 'test' -Ordinal $ordinal -Label ("run{0}" -f $run) -RunNumber $run -StepName $stepName -Command $stepCommand -WorkingDirectory $stepWorkDir -RequiredMarkers $stepMarkers -LogDirectory $gateDirectory
                [void]$stepResults.Add($result)
                if (-not $result.passed) {
                    $gatePassed = $false
                    break
                }
            }
        }
    }

    $gateFinishedAt = [DateTime]::UtcNow
    $gateDuration = [math]::Round(($gateFinishedAt - $gateStartedAt).TotalSeconds, 3)
    $summary = [ordered]@{
        schemaVersion = 1
        gate = $gateId
        phase = $gatePhase
        description = $gateDescription
        architectures = @($gateArchitectures)
        commit = $gitInfo.commit
        dirty = $gitInfo.dirty
        host = [System.Environment]::MachineName
        powershellVersion = $PSVersionTable.PSVersion.ToString()
        startedAtUtc = $gateStartedAt.ToString('o')
        finishedAtUtc = $gateFinishedAt.ToString('o')
        durationSeconds = $gateDuration
        runs = $gateRuns
        passed = $gatePassed
        steps = @($stepResults.ToArray())
    }
    $summaryJsonPath = Join-Path $gateDirectory 'summary.json'
    Write-Utf8File -Path $summaryJsonPath -Content (($summary | ConvertTo-Json -Depth 12))

    $markdown = New-Object System.Text.StringBuilder
    [void]$markdown.AppendLine("# Validation gate: $gateId")
    [void]$markdown.AppendLine("")
    [void]$markdown.AppendLine("- Phase: $gatePhase")
    [void]$markdown.AppendLine("- Description: $gateDescription")
    [void]$markdown.AppendLine("- Result: " + $(if ($gatePassed) { '**PASS**' } else { '**FAIL**' }))
    [void]$markdown.AppendLine("- Architectures: " + ($gateArchitectures -join ', '))
    [void]$markdown.AppendLine("- Runs: $gateRuns")
    [void]$markdown.AppendLine("- Commit: $($gitInfo.commit) (dirty: $($gitInfo.dirty))")
    [void]$markdown.AppendLine("- Started (UTC): $($gateStartedAt.ToString('o'))")
    [void]$markdown.AppendLine("- Finished (UTC): $($gateFinishedAt.ToString('o'))")
    [void]$markdown.AppendLine("")
    [void]$markdown.AppendLine("| Phase | Run | Step | Result | Exit | Markers missing | Log |")
    [void]$markdown.AppendLine("| --- | ---: | --- | --- | ---: | --- | --- |")
    foreach ($step in $stepResults) {
        $rowResult = if ($step.passed) { 'PASS' } else { 'FAIL' }
        $missing = if ($step.missingMarkers.Count -gt 0) { ($step.missingMarkers -join '; ') } else { '' }
        $rowName = ([string]$step.step) -replace '\|', '\|'
        $rowMissing = $missing -replace '\|', '\|'
        $rowLog = ("{0:D2}-{1}-{2}.log" -f $step.ordinal, $(if ($step.phase -eq 'setup') { 'setup' } else { "run$($step.run)" }), (([string]$step.step) -replace '[^A-Za-z0-9._-]', '_'))
        [void]$markdown.AppendLine("| $($step.phase) | $($step.run) | $rowName | $rowResult | $($step.exitCode) | $rowMissing | $rowLog |")
    }
    [void]$markdown.AppendLine("")
    [void]$markdown.AppendLine("## Commands")
    [void]$markdown.AppendLine("")
    foreach ($step in $stepResults) {
        $phaseLabel = if ($step.phase -eq 'setup') { 'setup' } else { "run $($step.run)" }
        $commandText = Format-CommandLine $step.command
        [void]$markdown.AppendLine("- $phaseLabel ``$($step.step)``: ``$commandText``")
    }
    $summaryMarkdownPath = Join-Path $gateDirectory 'summary.md'
    Write-Utf8File -Path $summaryMarkdownPath -Content $markdown.ToString()

    $summaryPaths += $summaryJsonPath
    if ($gatePassed) {
        Write-Host ("GATE {0}: PASS" -f $gateId)
    } else {
        Write-Host ("GATE {0}: FAIL" -f $gateId)
        $overallPassed = $false
    }
    Write-Host ("  summary: {0}" -f $summaryJsonPath)

    if (-not $gatePassed -and -not $ContinueOnFailure) {
        break
    }
}

if (-not $overallPassed) {
    exit 1
}
exit 0
