function Get-AmdPspU32LittleEndian {
    param([byte[]]$Bytes, [int]$Offset)
    if (-not $Bytes -or $Offset -lt 0 -or $Offset -gt ($Bytes.Length - 4)) {
        throw "PSP firmware field at offset $Offset is outside the input."
    }
    return [BitConverter]::ToUInt32($Bytes, $Offset)
}

function Get-AmdPspU16LittleEndian {
    param([byte[]]$Bytes, [int]$Offset)
    if (-not $Bytes -or $Offset -lt 0 -or $Offset -gt ($Bytes.Length - 2)) {
        throw "PSP firmware field at offset $Offset is outside the input."
    }
    return [BitConverter]::ToUInt16($Bytes, $Offset)
}

function Get-AmdNavi31PspV2Layout {
    param([Parameter(Mandatory)][string]$Path)

    if (-not [BitConverter]::IsLittleEndian) {
        throw 'This PSP firmware preflight requires a little-endian host.'
    }
    $bytes = [IO.File]::ReadAllBytes($Path)
    if ($bytes.Length -lt 36 -or $bytes.Length -gt 16MB) {
        throw 'PSP firmware must be between 36 bytes and 16 MiB.'
    }

    $containerSize = Get-AmdPspU32LittleEndian $bytes 0
    $headerSize = Get-AmdPspU32LittleEndian $bytes 4
    $headerMajor = Get-AmdPspU16LittleEndian $bytes 8
    $headerMinor = Get-AmdPspU16LittleEndian $bytes 10
    $ipMajor = Get-AmdPspU16LittleEndian $bytes 12
    $ipMinor = Get-AmdPspU16LittleEndian $bytes 14
    $ucodeVersion = Get-AmdPspU32LittleEndian $bytes 16
    $ucodeSize = Get-AmdPspU32LittleEndian $bytes 20
    $arrayOffset = Get-AmdPspU32LittleEndian $bytes 24
    $count = Get-AmdPspU32LittleEndian $bytes 32

    if ($containerSize -ne $bytes.Length -or $headerMajor -ne 2 -or
        $headerMinor -ne 0 -or $ipMajor -ne 13 -or $ipMinor -ne 0 -or
        $headerSize -lt 36 -or $headerSize -gt $bytes.Length -or
        $arrayOffset -lt $headerSize -or $arrayOffset -gt $bytes.Length -or
        $ucodeSize -eq 0 -or
        ([uint64]$ucodeSize -gt ([uint64]$bytes.Length - $arrayOffset)) -or
        $count -eq 0 -or $count -gt 12) {
        throw 'The input is not a bounded PSP 13.0 v2.0 firmware image.'
    }

    $tableBytes = [uint64]36 + ([uint64]$count * 16)
    if ($tableBytes -gt $arrayOffset -or $tableBytes -gt $bytes.Length) {
        throw 'The PSP v2.0 descriptor table overlaps the ucode array or exceeds the file.'
    }

    $names = @{
        1 = 'SOS'; 2 = 'SysDrv'; 3 = 'KDB'; 4 = 'TOC'; 5 = 'SPL'; 6 = 'RL'
        7 = 'SOC_DRV'; 8 = 'INTF_DRV'; 9 = 'DBG_DRV'; 10 = 'RAS_DRV'
        11 = 'IPKEYMGR_DRV'; 12 = 'SPDM_DRV'
    }
    $seen = [Collections.Generic.HashSet[uint32]]::new()
    $spans = [Collections.Generic.List[object]]::new()
    $components = [Collections.Generic.List[object]]::new()

    for ($index = 0; $index -lt $count; $index++) {
        $entryOffset = 36 + (16 * $index)
        $type = Get-AmdPspU32LittleEndian $bytes $entryOffset
        $version = Get-AmdPspU32LittleEndian $bytes ($entryOffset + 4)
        $relativeOffset = Get-AmdPspU32LittleEndian $bytes ($entryOffset + 8)
        $size = Get-AmdPspU32LittleEndian $bytes ($entryOffset + 12)
        if (-not $names.ContainsKey([int]$type) -or $size -eq 0) {
            throw "PSP v2.0 descriptor $index has an unknown type or empty component."
        }
        if (-not $seen.Add([uint32]$type)) {
            throw "PSP v2.0 descriptor type $type is duplicated."
        }
        $relativeEnd = [uint64]$relativeOffset + [uint64]$size
        $absoluteOffset = [uint64]$arrayOffset + [uint64]$relativeOffset
        $absoluteEnd = $absoluteOffset + [uint64]$size
        if ($relativeEnd -gt $ucodeSize -or $absoluteEnd -gt $bytes.Length) {
            throw "PSP v2.0 descriptor type $type is outside the ucode array or file."
        }
        foreach ($span in $spans) {
            if ([uint64]$relativeOffset -lt [uint64]$span.end -and
                [uint64]$span.start -lt $relativeEnd) {
                throw "PSP v2.0 descriptor type $type overlaps another component."
            }
        }
        $spans.Add([pscustomobject]@{
            start = [uint64]$relativeOffset
            end = $relativeEnd
        })
        $components.Add([ordered]@{
            type = [uint32]$type
            name = $names[[int]$type]
            version_hex = ('0x{0:x8}' -f $version)
            offset_bytes = [uint64]$relativeOffset
            size_bytes = [uint64]$size
            absolute_offset_bytes = $absoluteOffset
        })
    }

    $sysdrv = @($components | Where-Object { $_.type -eq 2 })
    $sos = @($components | Where-Object { $_.type -eq 1 })
    if ($sysdrv.Count -ne 1 -or $sos.Count -ne 1) {
        throw 'PSP v2.0 descriptor table must contain exactly one SysDrv and one SOS component.'
    }

    return [ordered]@{
        header_version = '2.0'
        header_size_bytes = [uint64]$headerSize
        psp_ip_version = ('{0}.{1}' -f $ipMajor, $ipMinor)
        ucode_version = ('0x{0:x8}' -f $ucodeVersion)
        ucode_array_offset_bytes = [uint64]$arrayOffset
        ucode_array_size_bytes = [uint64]$ucodeSize
        descriptor_count = [uint32]$count
        sysdrv = $sysdrv[0]
        sos = $sos[0]
        components = @($components.ToArray())
    }
}
