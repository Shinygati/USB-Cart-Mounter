param(
    [switch]$CheckOnly,
    [switch]$PackageOnly,
    [switch]$SkipLinux,
    [string]$DevkitProRoot = 'C:\devkitPro',
    [string]$ToolsDirectory = (Join-Path $PSScriptRoot '.build-tools')
)
$ErrorActionPreference = 'Stop'
$tools = [IO.Path]::GetFullPath($ToolsDirectory)
function Get-Download([string]$Url, [string]$Destination) {
    New-Item -ItemType Directory -Force ([IO.Path]::GetDirectoryName($Destination)) | Out-Null
    $curl = Get-Command curl.exe -ErrorAction SilentlyContinue
    $userAgent = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/131.0.0.0 Safari/537.36'
    if ($curl) {
        & $curl.Source -fL --retry 2 --max-time 600 -A $userAgent $Url -o $Destination
        if ($LASTEXITCODE -ne 0) { throw "Download failed: $Url" }
    } else {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        Invoke-WebRequest -UseBasicParsing -Uri $Url -OutFile $Destination -UserAgent $userAgent
    }
}
function Get-SevenZipExecutable {
    foreach ($name in @('7z.exe','7za.exe','7zr.exe')) {
        $command = Get-Command $name -ErrorAction SilentlyContinue
        if ($command) { return $command.Source }
    }
    foreach ($programRoot in @($env:ProgramFiles, ${env:ProgramFiles(x86)})) {
        if (!$programRoot) { continue }
        $installed = Join-Path $programRoot '7-Zip\7z.exe'
        if (Test-Path -LiteralPath $installed) { return $installed }
    }
    # Official standalone extractor; no system-wide 7-Zip installation is needed.
    $standalone = Join-Path $tools 'downloads\7zr.exe'
    if (!(Test-Path -LiteralPath $standalone)) {
        Get-Download 'https://www.7-zip.org/a/7zr.exe' $standalone
    }
    return $standalone
}
$compiler = Join-Path $env:WINDIR 'Microsoft.NET\Framework64\v4.0.30319\csc.exe'
if (!(Test-Path -LiteralPath $compiler)) {
    if ($CheckOnly) { throw 'Windows .NET Framework 4.x is missing.' }
    Write-Host 'Enabling Windows .NET Framework 4.x. Windows may request administrator approval.'
    $enable = 'Enable-WindowsOptionalFeature -Online -FeatureName NetFx4-AdvSrvs -All -NoRestart -ErrorAction Stop'
    $install = Start-Process -FilePath powershell.exe -Verb RunAs -ArgumentList @('-NoProfile','-Command',$enable) -WindowStyle Hidden -Wait -PassThru
    if ($install.ExitCode -ne 0 -or !(Test-Path -LiteralPath $compiler)) { throw '.NET Framework setup did not complete. Restart Windows if requested, then rerun the launcher.' }
}
Write-Host '[OK] Windows .NET Framework compiler'
$bash = Join-Path $DevkitProRoot 'msys2\usr\bin\bash.exe'
$needsMsys = !$PackageOnly -or !$SkipLinux
if ($needsMsys -and !(Test-Path -LiteralPath $bash)) {
    # Use devkitPro's official base MSYS archive, as its Windows installer does.
    $portable = Join-Path ([IO.Path]::GetTempPath()) 'USBCartMounterTools\devkitPro'
    if ($PSBoundParameters.ContainsKey('DevkitProRoot') -and $DevkitProRoot -ne 'C:\devkitPro') { $portable = [IO.Path]::GetFullPath($DevkitProRoot) }
    $DevkitProRoot = $portable
    $bash = Join-Path $portable 'msys2\usr\bin\bash.exe'
    if (!(Test-Path -LiteralPath $bash)) {
        if ($CheckOnly) { throw 'devkitPro/MSYS2 is missing. Run the launcher without -CheckOnly to install it.' }
        if ($portable -match '\s') { throw 'Choose a -DevkitProRoot path without spaces for devkitPro installation.' }
        $index = Join-Path $tools 'downloads\devkitProUpdate.ini'
        Get-Download 'https://downloads.devkitpro.org/devkitProUpdate.ini' $index
        $section = '' ; $baseArchive = $null
        foreach ($line in Get-Content -LiteralPath $index) {
            if ($line -match '^\s*\[([^\]]+)\]') { $section = $Matches[1] }
            elseif ($section -eq 'msys2' -and $line -match '^File=(.+)$') { $baseArchive = $Matches[1].Trim() }
        }
        if (!$baseArchive -or $baseArchive -notmatch '^[A-Za-z0-9_.-]+\.7z$') { throw 'Unexpected devkitPro base archive metadata.' }
        $archive = Join-Path $tools ('downloads\' + $baseArchive)
        Get-Download ('https://downloads.devkitpro.org/' + $baseArchive) $archive
        New-Item -ItemType Directory -Force $portable | Out-Null
        $sevenZipExe = Get-SevenZipExecutable
        & $sevenZipExe x -y "-o$portable" $archive
        if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $bash)) { throw 'devkitPro base archive extraction failed.' }
        $fstab = Join-Path $portable 'msys2\etc\fstab'
        $profiles = [IO.Path]::GetDirectoryName($env:USERPROFILE).Replace('\','/')
        $mounts = [IO.File]::ReadAllText($fstab).Replace('#{DEVKITPRO}', $portable.Replace('\','/')).Replace('#{PROFILES_ROOT}', $profiles)
        [IO.File]::WriteAllText($fstab, $mounts, (New-Object Text.UTF8Encoding($false)))
        & $bash --login -c exit
        if ($LASTEXITCODE -ne 0) { throw 'devkitPro shell initialization failed.' }
    }
}
if ($needsMsys) {
    $msysBin = Split-Path -Parent $bash
    $env:PATH = $msysBin + ';' + $env:PATH
    $env:DEVKITPRO = '/opt/devkitpro'
    $packageScript = (Join-Path $PSScriptRoot 'setup-devkit-packages.sh').Replace('\','/')
    $packageMode = if ($PackageOnly) { '--package-only' } else { '--full' }
    & $bash $packageScript --check $packageMode | Out-Host
    $checkExit = $LASTEXITCODE
    if ($checkExit -eq 2 -and !$CheckOnly) {
        Write-Host 'Installing missing devkitPro/MSYS2 packages and required package-manager updates...'
        & $bash $packageScript --install $packageMode | Out-Host
        if ($LASTEXITCODE -ne 0) { throw 'devkitPro package installation failed. If access was denied, run the batch launcher as administrator.' }
    } elseif ($checkExit -ne 0) { throw 'devkitPro package checks failed. Run the launcher without -CheckOnly to install missing packages.' }
}
if (!$SkipLinux) {
    $dotnet = Get-Command dotnet.exe -ErrorAction SilentlyContinue
    $localDotnet = Join-Path $tools 'dotnet\dotnet.exe'
    $dotnetPath = $null
    $hasSdk = $false
    $candidates = @()
    if ($dotnet) { $candidates += $dotnet.Source }
    if (Test-Path -LiteralPath $localDotnet) { $candidates += $localDotnet }
    foreach ($candidate in $candidates) {
        if (@(& $candidate --list-sdks | Where-Object { $_ -match '^10\.' }).Count -gt 0) {
            $dotnetPath = $candidate; $hasSdk = $true; break
        }
    }
    if (!$hasSdk) {
        if ($CheckOnly) { throw '.NET SDK 10 is missing. Run the launcher without -CheckOnly to install it locally.' }
        $metadata = Join-Path $tools 'downloads\dotnet-10-releases.json'
        Get-Download 'https://builds.dotnet.microsoft.com/dotnet/release-metadata/10.0/releases.json' $metadata
        $releases = Get-Content -LiteralPath $metadata -Raw | ConvertFrom-Json
        $sdk = $releases.releases | ForEach-Object { $_.sdk } | Where-Object { $_.version -eq $releases.'latest-sdk' } | Select-Object -First 1
        $sdkFile = $sdk.files | Where-Object { $_.rid -eq 'win-x64' -and $_.url -like '*.zip' } | Select-Object -First 1
        if (!$sdkFile) { throw 'No Windows x64 .NET SDK 10 ZIP was found in Microsoft release metadata.' }
        $sdkArchive = Join-Path $tools 'downloads\dotnet-sdk-10-win-x64.zip'
        Get-Download $sdkFile.url $sdkArchive
        if ((Get-FileHash -LiteralPath $sdkArchive -Algorithm SHA512).Hash.ToLowerInvariant() -ne $sdkFile.hash.ToLowerInvariant()) { throw '.NET SDK download checksum mismatch.' }
        $sdkRoot = Join-Path $tools 'dotnet'
        if (Test-Path -LiteralPath $sdkRoot) { throw 'An incomplete local SDK folder exists. Rename patcher/.build-tools/dotnet and rerun setup.' }
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [IO.Compression.ZipFile]::ExtractToDirectory($sdkArchive, $sdkRoot)
        $dotnetPath = Join-Path $sdkRoot 'dotnet.exe'
        if (@(& $dotnetPath --list-sdks | Where-Object { $_ -match '^10\.' }).Count -eq 0) { throw 'The local .NET SDK did not initialize.' }
    }
    $env:PATH = [IO.Path]::GetDirectoryName($dotnetPath) + ';' + $env:PATH
    $env:DOTNET_ROOT = [IO.Path]::GetDirectoryName($dotnetPath)
    $env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
    Write-Host '[OK] .NET SDK 10'
}
Write-Host 'Dependency checks complete. FS dumps are not used during setup or compilation.'
[PSCustomObject]@{ BashPath = $bash }
