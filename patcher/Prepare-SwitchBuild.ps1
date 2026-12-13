param(
    [Parameter(Mandatory=$true)][string]$Repository,
    [string]$BuildDirectory = (Join-Path ([IO.Path]::GetTempPath()) 'USBCartMounterBuild')
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $Repository).Path.TrimEnd('\')
$parent = [IO.Path]::GetFullPath($BuildDirectory).TrimEnd('\')
if ($parent -match '\s') { throw 'The Switch build workspace must not contain spaces. Set -SwitchBuildDirectory to a path without spaces.' }
$buildRoot = Join-Path $parent ('build-' + [Guid]::NewGuid().ToString('N'))
if ($buildRoot.StartsWith($root + '\', [StringComparison]::OrdinalIgnoreCase)) { throw 'Choose a Switch build workspace outside the source repository.' }
New-Item -ItemType Directory -Force $buildRoot | Out-Null
Write-Host "Preparing Switch build workspace: $buildRoot"
# Copy only component sources/dependencies. Never copy FS dumps, payloads, or release archives.
# A real copy is intentional: Make resolves links back to the path containing spaces.
foreach ($name in @('common','source','sysmodule','overlay','manager','bootloader','tools')) {
    $source = Join-Path $root $name
    $destination = Join-Path $buildRoot $name
    # Exclude the Manager binary by name: '*.nro' would also exclude Makefile.nro.
    $copyLog = & robocopy.exe $source $destination /E /XJ /R:1 /W:1 /NFL /NDL /NJH /NJS /NP /XD build out release debug output /XF *.kip *.kip1 *.kips *.o *.d *.elf *.nso *.nsp USBCartManager.nro *.ovl *.npdm *.nacp
    $copyExit = $LASTEXITCODE
    if ($copyExit -ge 8) { $copyLog | Out-Host; throw "Could not copy the $name component into the build workspace (robocopy exit $copyExit)." }
}
foreach ($required in @('sysmodule\Makefile.sysmodule','sysmodule\build_sysmodule.sh','overlay\Makefile.overlay','overlay\build_overlay.sh','manager\Makefile.nro','bootloader\build_hekate.sh','bootloader\hekate\Makefile','bootloader\hekate\Versions.inc','bootloader\hekate\LICENSE','bootloader\hekate\bootloader\hos\hos.c','bootloader\hekate\nyx\nyx_gui\frontend\gui.c')) {
    if (!(Test-Path -LiteralPath (Join-Path $buildRoot $required) -PathType Leaf)) { throw "Required build input was not staged: $required" }
}
Write-Output $buildRoot
