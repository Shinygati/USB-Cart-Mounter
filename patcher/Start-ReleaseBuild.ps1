param(
    [switch]$CheckOnly,
    [switch]$SetupOnly,
    [switch]$PackageOnly,
    [switch]$SkipLinux,
    [switch]$NoPause,
    [string]$DevkitProRoot = 'C:\devkitPro',
    [string]$SwitchBuildDirectory = (Join-Path ([IO.Path]::GetTempPath()) 'USBCartMounterBuild')
)
$ErrorActionPreference = 'Stop'
$buildExit = 0
try {
    # Import into the launcher scope before nested setup/build scripts use them.
    # This also avoids inheriting an incompatible module path from PowerShell 7.
    $env:PSModulePath = (Join-Path $PSHOME 'Modules') + ';' + $env:PSModulePath
    foreach ($module in @('Microsoft.PowerShell.Utility','Microsoft.PowerShell.Management','Microsoft.PowerShell.Archive')) {
        Import-Module $module -Global -ErrorAction Stop
    }
    Write-Host 'USB Cart Mounter - dependency setup and release build' -ForegroundColor Cyan
    $setup = & (Join-Path $PSScriptRoot 'Ensure-BuildDependencies.ps1') -CheckOnly:$CheckOnly -PackageOnly:$PackageOnly -SkipLinux:$SkipLinux -DevkitProRoot $DevkitProRoot
    if (!$CheckOnly -and !$SetupOnly) {
        & (Join-Path $PSScriptRoot 'Compile-Release.ps1') -PackageOnly:$PackageOnly -SkipLinux:$SkipLinux -BashPath $setup.BashPath -SwitchBuildDirectory $SwitchBuildDirectory
    }
    Write-Host 'Completed successfully.' -ForegroundColor Green
} catch {
    Write-Host ('Build/setup failed: ' + $_.Exception.Message) -ForegroundColor Red
    $buildExit = 1
} finally {
    if (!$NoPause) { [void](Read-Host 'Press Enter to close') }
}
exit $buildExit
