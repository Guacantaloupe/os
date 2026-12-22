function Save-QemuDisplaySnapshot {
    param(
        [Parameter(Mandatory)][int]$Port,
        [Parameter(Mandatory)][string]$Path
    )

    $client = [Net.Sockets.TcpClient]::new()
    try {
        $client.Connect([Net.IPAddress]::Loopback, $Port)
        $stream = $client.GetStream()
        $stream.ReadTimeout = 10000
        $stream.WriteTimeout = 10000
        $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $false, 1024, $true)
        $writer = [IO.StreamWriter]::new($stream, [Text.UTF8Encoding]::new($false), 1024, $true)
        $writer.AutoFlush = $true
        try {
            $greeting = $reader.ReadLine() | ConvertFrom-Json
            if (-not $greeting.QMP) { throw 'Invalid QMP greeting.' }
            foreach ($command in @(
                @{ execute = 'qmp_capabilities' },
                @{ execute = 'screendump'; arguments = @{ filename = $Path } }
            )) {
                $writer.WriteLine(($command | ConvertTo-Json -Compress -Depth 4))
                $received = $false
                for ($i = 0; $i -lt 64; ++$i) {
                    $line = $reader.ReadLine()
                    if ($null -eq $line) { throw 'QMP connection closed.' }
                    $message = $line | ConvertFrom-Json
                    if ($message.PSObject.Properties.Name -contains 'error') {
                        throw "QMP command failed: $($message.error.desc)"
                    }
                    if ($message.PSObject.Properties.Name -contains 'return') {
                        $received = $true
                        break
                    }
                }
                if (-not $received) { throw 'QMP command response missing.' }
            }
        } finally {
            $writer.Dispose()
            $reader.Dispose()
        }
    } finally {
        $client.Dispose()
    }
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf) -or
        (Get-Item -LiteralPath $Path).Length -le 1024) {
        throw 'QEMU did not create a display snapshot.'
    }
}
