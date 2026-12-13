# Shared checks for full builds and -PackageOnly. Never bypass mismatched FS inputs.
function Assert-ReleaseInputs {
    param([Parameter(Mandatory=$true)][string]$Repository)

    foreach ($spec in @(
        @{Manifest='patcher\patches\release.json'; Layout='bootloader\compat\layout.json'; Header='bootloader\compat\usbcart_layout.h'; Symbol='usbcart_kip_hash'},
        @{Manifest='patcher\patches\23.6.0.json'; Layout='bootloader\compat\layout-23.6.0.json'; Header='bootloader\compat\usbcart236_layout.h'; Symbol='usbcart236_kip_hash'}
    )) {
        $manifest = Get-Content -LiteralPath (Join-Path $Repository $spec.Manifest) -Raw | ConvertFrom-Json
        $compatibility = Get-Content -LiteralPath (Join-Path $Repository $spec.Layout) -Raw | ConvertFrom-Json
        if ($manifest.target_sha256 -notmatch '^[0-9a-fA-F]{64}$' -or $manifest.target_sha256 -ne $compatibility.target_hash) {
            throw 'The FS delta and compatibility bootloader describe different KIPs. Use matching release inputs.'
        }
        $compatHeader = Get-Content -LiteralPath (Join-Path $Repository $spec.Header) -Raw
        $hashArray = [regex]::Match($compatHeader, ($spec.Symbol + '\[32\]\s*=\s*\{([^}]+)\}')).Groups[1].Value
        $headerHash = (([regex]::Matches($hashArray, '0x([0-9a-fA-F]{2})') | ForEach-Object { $_.Groups[1].Value }) -join '').ToLowerInvariant()
        if ($headerHash -ne $manifest.target_sha256) {
            throw 'The compatibility header does not match the FS delta. Regenerate matching release inputs.'
        }
    }
}

function Assert-CompatibilityPayload {
    param(
        [Parameter(Mandatory=$true)][string]$Payload,
        [Parameter(Mandatory=$true)][string]$VersionsFile
    )

    # Hekate encodes major/minor/hotfix as ASCII digits and the release as a raw
    # byte. Derive all four from the source that built the payload, rather than
    # rejecting a newer compatibility revision with a stale hard-coded byte.
    $versions = Get-Content -LiteralPath $VersionsFile -Raw
    $expected = @()
    foreach ($name in @('BLVERSION_MAJOR','BLVERSION_MINOR','BLVERSION_HOTFX','BLVERSION_REL')) {
        $match = [regex]::Match($versions, "(?m)^\s*$name\s*:=\s*(\d+)\s*(?:#[^\r\n]*)?\r?$")
        if (!$match.Success) { throw "Missing or invalid $name in $VersionsFile." }
        $value = [int]$match.Groups[1].Value
        if ($name -eq 'BLVERSION_REL') {
            if ($value -gt 255) { throw "Invalid $name in $VersionsFile." }
            $expected += $value
        } else {
            if ($value -gt 9) { throw "Invalid $name in $VersionsFile." }
            $expected += 48 + $value
        }
    }
    $bytes = [IO.File]::ReadAllBytes($Payload)
    if ($bytes.Length -lt 0x124 -or [BitConverter]::ToUInt32($bytes, 0x118) -ne 0x43544349) {
        throw 'The compatibility payload has invalid metadata. Run a full build before using -PackageOnly.'
    }
    for ($index = 0; $index -lt 4; $index++) {
        if ($bytes[0x11c + $index] -ne $expected[$index]) {
            throw 'The compatibility payload version does not match the bundled Hekate source. Run a full build before using -PackageOnly.'
        }
    }
}

function Assert-Emummc236Module {
    param([Parameter(Mandatory=$true)][string]$ModuleFile, [Parameter(Mandatory=$true)][string]$HeaderFile)
    $header = Get-Content -LiteralPath $HeaderFile -Raw
    $array = [regex]::Match($header, 'usbcart236_module_hash\[32\]\s*=\s*\{([^}]+)\}').Groups[1].Value
    $expected = (([regex]::Matches($array, '0x([0-9a-fA-F]{2})') | ForEach-Object { $_.Groups[1].Value }) -join '').ToLowerInvariant()
    if ((Get-Item -LiteralPath $ModuleFile).Length -ne 0x5a080 -or $expected.Length -ne 64 -or
        (Get-FileHash -LiteralPath $ModuleFile -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected) {
        throw 'The 23.6.0 emuMMC module does not match this build. Run a full build before packaging.'
    }
}
