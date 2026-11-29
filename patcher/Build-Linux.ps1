param(
    [Parameter(Mandatory=$true)][string]$PatchFile,
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '..\release'),
    [string]$ToolsDirectory = (Join-Path $PSScriptRoot '.build-tools'),
    [string]$NuGetConfig,
    [string]$PackageDirectory,
    [string]$MsysBin = 'C:\devkitPro\msys2\usr\bin'
)
$ErrorActionPreference = 'Stop'
$env:AVALONIA_TELEMETRY_OPTOUT = '1'
$env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
Get-Command dotnet -ErrorAction Stop | Out-Null
$patch = (Resolve-Path -LiteralPath $PatchFile).Path
$out = [IO.Path]::GetFullPath($OutputDirectory)
$tools = [IO.Path]::GetFullPath($ToolsDirectory)
New-Item -ItemType Directory -Force $out,$tools | Out-Null
$appDir = Join-Path $tools ('AppDir-' + [Guid]::NewGuid().ToString('N'))
$binaryDir = Join-Path $appDir 'usr\bin'
New-Item -ItemType Directory -Force $binaryDir | Out-Null
$project = Join-Path $PSScriptRoot 'Linux\Patcher.Linux.csproj'
if (!$NuGetConfig) {
    $feed = Join-Path $tools 'nuget-feed'
    & (Join-Path $PSScriptRoot 'Fetch-LinuxDependencies.ps1') -FeedDirectory $feed
    $NuGetConfig = Join-Path $tools 'NuGet.Local.Config'
    $escapedFeed = [Security.SecurityElement]::Escape($feed)
    [IO.File]::WriteAllText($NuGetConfig, ('<configuration><packageSources><clear/><add key="local" value="' + $escapedFeed + '"/></packageSources></configuration>'))
}
$restoreArgs = @('restore', $project, '-r', 'linux-x64')
if ($NuGetConfig) { $restoreArgs += @('--configfile', (Resolve-Path -LiteralPath $NuGetConfig).Path) }
if ($PackageDirectory) { $restoreArgs += @('--packages', [IO.Path]::GetFullPath($PackageDirectory)) }
& dotnet @restoreArgs
if ($LASTEXITCODE -ne 0) { throw 'Linux dependency restore failed.' }
& dotnet publish $project -c Release -r linux-x64 --self-contained true --no-restore -o $binaryDir "-p:PatchFile=$patch"
if ($LASTEXITCODE -ne 0) { throw 'Linux patcher compilation failed.' }
foreach ($name in @('AppRun','usbcart-patcher.desktop','usbcart-patcher.svg')) {
    $content = [IO.File]::ReadAllText((Join-Path $PSScriptRoot "Linux\$name")).Replace("`r`n", "`n")
    [IO.File]::WriteAllText((Join-Path $appDir $name), $content, (New-Object Text.UTF8Encoding($false)))
}
Copy-Item -LiteralPath (Join-Path $appDir 'usbcart-patcher.svg') -Destination (Join-Path $appDir '.DirIcon')
$runtime = Join-Path $tools 'runtime-x86_64'
$runtimeHash = '617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46'
if (!(Test-Path -LiteralPath $runtime)) {
    & curl.exe -fL --retry 2 --max-time 120 'https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-x86_64' -o $runtime
    if ($LASTEXITCODE -ne 0) { throw 'Could not download AppImage runtime.' }
}
if ((Get-FileHash -LiteralPath $runtime -Algorithm SHA256).Hash.ToLowerInvariant() -ne $runtimeHash) {
    throw 'AppImage runtime checksum changed. Review/update the pinned runtime SHA-256 before rebuilding.'
}
$squash = Join-Path $tools 'usr\bin\mksquashfs.exe'
if (!(Test-Path -LiteralPath $squash) -or !(Test-Path -LiteralPath (Join-Path $tools 'usr\bin\msys-lzo2-2.dll'))) {
    foreach ($package in @('squashfs-tools-4.7.5-1-x86_64.pkg.tar.zst','liblzo2-2.10-3-x86_64.pkg.tar.zst')) {
        $download = Join-Path $tools $package
        & curl.exe -fL --retry 2 --max-time 120 "https://repo.msys2.org/msys/x86_64/$package" -o $download
        if ($LASTEXITCODE -ne 0) { throw "Could not download $package" }
        # GNU tar otherwise treats the colon in C:/... as a remote-host separator.
        & (Join-Path $MsysBin 'tar.exe') --force-local -xf ($download.Replace('\','/')) -C ($tools.Replace('\','/'))
        if ($LASTEXITCODE -ne 0) { throw "Could not extract $package" }
    }
}
# Keep MSYS loader dependencies beside the tool, without modifying the MSYS installation.
Copy-Item -Path (Join-Path $MsysBin 'msys-*.dll') -Destination (Join-Path $tools 'usr\bin') -Force
# Report missing DLLs as a console failure instead of a desktop loader dialog.
if (!('USBCartPackaging.ErrorMode' -as [type])) {
    Add-Type -TypeDefinition 'namespace USBCartPackaging { public static class ErrorMode { [System.Runtime.InteropServices.DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode); } }'
}
$oldErrorMode = [USBCartPackaging.ErrorMode]::SetErrorMode(0x8003)
try {
    & $squash -version
    if ($LASTEXITCODE -ne 0) { throw "SquashFS dependencies unavailable ($LASTEXITCODE). Check $tools/usr/bin DLLs." }
    $filesystem = Join-Path $tools ('filesystem-' + [Guid]::NewGuid().ToString('N') + '.squashfs')
    & $squash ($appDir.Replace('\','/')) ($filesystem.Replace('\','/')) -noappend -all-root -no-xattrs -comp gzip -processors 2 -mem 256M -no-progress -p 'AppRun m 755 0 0' -p 'usr/bin/USBCartMounter-Linux m 755 0 0'
    if ($LASTEXITCODE -ne 0) { throw 'AppImage SquashFS creation failed.' }
    $appImage = Join-Path $out 'USBCartMounter-Patcher-x86_64.AppImage'
    $output = [IO.File]::Create($appImage)
    try {
        foreach ($part in @($runtime,$filesystem)) {
            $inputStream = [IO.File]::OpenRead($part)
            try { $inputStream.CopyTo($output) } finally { $inputStream.Dispose() }
        }
    } finally { $output.Dispose() }
    & (Join-Path $tools 'usr\bin\unsquashfs.exe') -s -offset ((Get-Item -LiteralPath $runtime).Length) ($appImage.Replace('\','/'))
    if ($LASTEXITCODE -ne 0) { throw 'AppImage filesystem verification failed.' }
    Write-Host "Linux x86_64 patcher: $appImage"
} finally { [void][USBCartPackaging.ErrorMode]::SetErrorMode($oldErrorMode) }
