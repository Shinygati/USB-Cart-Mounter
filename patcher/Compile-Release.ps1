param(
    [switch]$PackageOnly,
    [switch]$SkipLinux,
    [string]$BashPath = 'C:\devkitPro\msys2\usr\bin\bash.exe',
    [string]$SwitchBuildDirectory = (Join-Path ([IO.Path]::GetTempPath()) 'USBCartMounterBuild'),
    [string]$NuGetConfig,
    [string]$PackageDirectory,
    [string]$LinuxToolsDirectory = (Join-Path $PSScriptRoot '.build-tools')
)
$ErrorActionPreference = 'Stop'
$root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
. (Join-Path $PSScriptRoot 'Release-Validation.ps1')
Assert-ReleaseInputs -Repository $root
# .NET Framework's asset checker uses legacy Windows path limits. Keep the
# package inputs short even when the source checkout is deeply nested.
$private = Join-Path ([IO.Path]::GetTempPath()) 'USBCartMounterRelease'
$release = Join-Path $root 'release'
New-Item -ItemType Directory -Force $private,$release | Out-Null
$componentRoot = $root
if (!$PackageOnly) {
    if (!(Test-Path -LiteralPath $BashPath)) { throw 'Set -BashPath to your devkitPro MSYS2 bash.exe.' }
    $componentRoot = & (Join-Path $PSScriptRoot 'Prepare-SwitchBuild.ps1') -Repository $root -BuildDirectory $SwitchBuildDirectory
    & $BashPath (Join-Path $PSScriptRoot 'compile-switch.sh').Replace('\','/') $componentRoot
    if ($LASTEXITCODE -ne 0) { throw "Switch compilation failed. See the build error above. Workspace retained at: $componentRoot" }
}
$stage = Join-Path $private ('release-stage-' + [Guid]::NewGuid().ToString('N'))
$sd = Join-Path $stage 'SD-Files'
New-Item -ItemType Directory -Force $sd | Out-Null
$files = @{
    'atmosphere\contents\420000000000CA4D\exefs.nsp' = 'sysmodule\cm_usb.nsp'
    'switch\.overlays\usbcart.ovl' = 'overlay\usbcart.ovl'
    'switch\USBCartManager\USBCartManager.nro' = 'manager\USBCartManager.nro'
    'bootloader\payloads\USBCartMounter-hekate-6.5.5.bin' = 'bootloader\USBCartMounter-hekate-6.5.5.bin'
    'bootloader\sys\usbcart-emummc-2360.kipm' = 'bootloader\USBCartMounter-emummc-2360.kipm'
    'bootloader\sys\nyx.bin' = 'bootloader\USBCartMounter-nyx.bin'
    'atmosphere\reboot_payload.bin' = 'bootloader\USBCartMounter-hekate-6.5.5.bin'
    'bootloader\update.bin' = 'bootloader\USBCartMounter-hekate-6.5.5.bin'
}
foreach ($entry in $files.GetEnumerator()) {
    $source = Join-Path $componentRoot $entry.Value
    if (!(Test-Path -LiteralPath $source)) { throw "Missing compiled component: $source" }
    $destination = Join-Path $sd $entry.Key
    New-Item -ItemType Directory -Force ([IO.Path]::GetDirectoryName($destination)) | Out-Null
    Copy-Item -LiteralPath $source -Destination $destination
    if (!$PackageOnly) { Copy-Item -LiteralPath $source -Destination (Join-Path $root $entry.Value) -Force }
}
Assert-Emummc236Module -ModuleFile (Join-Path $sd 'bootloader\sys\usbcart-emummc-2360.kipm') -HeaderFile (Join-Path $componentRoot 'bootloader\compat\usbcart236_module.h')
if (!$PackageOnly) { Copy-Item -LiteralPath (Join-Path $componentRoot 'bootloader\compat\usbcart236_module.h') -Destination (Join-Path $root 'bootloader\compat\usbcart236_module.h') -Force }
Assert-CompatibilityPayload -Payload (Join-Path $sd 'bootloader\payloads\USBCartMounter-hekate-6.5.5.bin') `
    -VersionsFile (Join-Path $componentRoot 'bootloader\hekate\Versions.inc')
$templates = Join-Path $PSScriptRoot 'SD-Templates'
$bootIni = Join-Path $sd 'bootloader\ini'
New-Item -ItemType Directory -Force $bootIni | Out-Null
Copy-Item -LiteralPath (Join-Path $templates 'usbcart.ini') -Destination $bootIni
Copy-Item -LiteralPath (Join-Path $templates 'USBCartMounter-README.txt') -Destination $sd
Copy-Item -LiteralPath (Join-Path $root 'bootloader\LICENSE') -Destination (Join-Path $sd 'bootloader\payloads\USBCartMounter-hekate-LICENSE.txt')
$emuSource = Join-Path $sd 'licenses\emummc'
New-Item -ItemType Directory -Force $emuSource | Out-Null
Copy-Item -LiteralPath (Join-Path $root 'bootloader\emummc\LICENSE') -Destination $emuSource
$hekateSourceName = 'USBCartMounter-hekate-6.5.5-source.tar.gz'
$hekateSource = Join-Path $componentRoot ('bootloader\' + $hekateSourceName)
if (!(Test-Path -LiteralPath $hekateSource)) { throw 'Missing corresponding hekate source archive. Build the compatibility payload before packaging.' }
Copy-Item -LiteralPath $hekateSource -Destination (Join-Path $stage $hekateSourceName)
if (!$PackageOnly) { Copy-Item -LiteralPath $hekateSource -Destination (Join-Path $root ('bootloader\' + $hekateSourceName)) -Force }
Copy-Item -LiteralPath (Join-Path $componentRoot 'bootloader\USBCartMounter-emummc-source.tar.gz') -Destination $stage
if (!$PackageOnly) { Copy-Item -LiteralPath (Join-Path $componentRoot 'bootloader\USBCartMounter-emummc-source.tar.gz') -Destination (Join-Path $root 'bootloader\USBCartMounter-emummc-source.tar.gz') -Force }
$usbLicense = Join-Path $sd 'licenses\libusbhsfs'
New-Item -ItemType Directory -Force $usbLicense | Out-Null
Copy-Item -LiteralPath (Join-Path $root 'sysmodule\licenses\libusbhsfs-GPL-2.0-or-later.md') -Destination $usbLicense
Copy-Item -LiteralPath (Join-Path $root 'sysmodule\licenses\README.txt') -Destination $usbLicense
$flag = Join-Path $sd 'atmosphere\contents\420000000000CA4D\flags\boot2.flag'
New-Item -ItemType Directory -Force ([IO.Path]::GetDirectoryName($flag)) | Out-Null
[IO.File]::WriteAllBytes($flag, [byte[]]@())
$patch = Join-Path $PSScriptRoot 'patches\release.ucpatch'
& (Join-Path $PSScriptRoot 'Build.ps1') -SdFilesDirectory $sd -OutputDirectory $stage
if (!$SkipLinux) {
    $linuxArgs = @{ PatchFile=$patch; OutputDirectory=$stage; ToolsDirectory=$LinuxToolsDirectory; MsysBin=(Split-Path -Parent $BashPath) }
    if ($NuGetConfig) { $linuxArgs.NuGetConfig=$NuGetConfig }
    if ($PackageDirectory) { $linuxArgs.PackageDirectory=$PackageDirectory }
    & (Join-Path $PSScriptRoot 'Build-Linux.ps1') @linuxArgs
}
# Publish only known release artifacts. Keep previous SD folder contents in private build output.
$existingSd = Join-Path $release 'SD-Files'
if (Test-Path -LiteralPath $existingSd) {
    $resolvedSd = [IO.Path]::GetFullPath($existingSd)
    $backupSd = [IO.Path]::GetFullPath((Join-Path $stage 'previous-SD-Files'))
    if (!$resolvedSd.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase) -or !$backupSd.StartsWith($private + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Unexpected SD folder move target.' }
    Move-Item -LiteralPath $resolvedSd -Destination $backupSd
}
Copy-Item -LiteralPath $sd -Destination $release -Recurse
$names = @('USBCartMounter-Patcher.exe','README.txt',$hekateSourceName,'USBCartMounter-emummc-source.tar.gz')
if (!$SkipLinux) { $names += 'USBCartMounter-Patcher-x86_64.AppImage' }
foreach ($name in $names) { Copy-Item -LiteralPath (Join-Path $stage $name) -Destination $release -Recurse -Force }
# Package the fresh stage so unrelated files in an existing release directory
# cannot enter the public ZIP.
$public = @($sd) + @($names | ForEach-Object { Join-Path $stage $_ })
$package = Join-Path $release 'USBCartMounter-Patcher.zip'
Compress-Archive -LiteralPath $public -DestinationPath $package -Force
Write-Host "Release ready: $release"
Write-Host 'Contains the patcher(s), SD-Files folder and instructions. No full FS KIP is distributed.'
