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
$private = Join-Path $root 'build\release-staging'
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
}
foreach ($entry in $files.GetEnumerator()) {
    $source = Join-Path $componentRoot $entry.Value
    if (!(Test-Path -LiteralPath $source)) { throw "Missing compiled component: $source" }
    $destination = Join-Path $sd $entry.Key
    New-Item -ItemType Directory -Force ([IO.Path]::GetDirectoryName($destination)) | Out-Null
    Copy-Item -LiteralPath $source -Destination $destination
    if (!$PackageOnly) { Copy-Item -LiteralPath $source -Destination (Join-Path $root $entry.Value) -Force }
}
$templates = Join-Path $PSScriptRoot 'SD-Templates'
$bootIni = Join-Path $sd 'bootloader\ini'
New-Item -ItemType Directory -Force $bootIni | Out-Null
Copy-Item -LiteralPath (Join-Path $templates 'usbcart.ini') -Destination $bootIni
Copy-Item -LiteralPath (Join-Path $templates 'USBCartMounter-README.txt') -Destination $sd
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
$names = @('USBCartMounter-Patcher.exe','README.txt')
if (!$SkipLinux) { $names += 'USBCartMounter-Patcher-x86_64.AppImage' }
foreach ($name in $names) { Copy-Item -LiteralPath (Join-Path $stage $name) -Destination $release -Force }
$public = @((Join-Path $release 'SD-Files')) + @($names | ForEach-Object { Join-Path $release $_ })
$package = Join-Path $release 'USBCartMounter-Patcher.zip'
Compress-Archive -LiteralPath $public -DestinationPath $package -Force
Write-Host "Release ready: $release"
Write-Host 'Contains the patcher(s), SD-Files folder and instructions. No full FS KIP is distributed.'
