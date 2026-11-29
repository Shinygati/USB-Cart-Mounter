param([Parameter(Mandatory=$true)][string]$FeedDirectory)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$feed = [IO.Path]::GetFullPath($FeedDirectory)
New-Item -ItemType Directory -Force $feed | Out-Null
$queue = New-Object 'Collections.Generic.Queue[string]'
@('Avalonia.Desktop|11.3.9','Avalonia.Themes.Fluent|11.3.9',
  'Microsoft.NETCore.App.Runtime.linux-x64|10.0.15',
  'Microsoft.NETCore.App.Host.linux-x64|10.0.15',
  'Microsoft.AspNetCore.App.Runtime.linux-x64|10.0.15') | ForEach-Object { $queue.Enqueue($_) }
$seen = @{}
while ($queue.Count) {
    $item = $queue.Dequeue()
    if ($seen.ContainsKey($item)) { continue }; $seen[$item] = $true
    $id,$version = $item.Split('|'); $id = $id.ToLowerInvariant(); $version = $version.ToLowerInvariant()
    $path = Join-Path $feed "$id.$version.nupkg"
    if (!(Test-Path -LiteralPath $path)) {
        & curl.exe -fsSL --retry 2 --max-time 120 "https://api.nuget.org/v3-flatcontainer/$id/$version/$id.$version.nupkg" -o $path
        if ($LASTEXITCODE -ne 0) { throw "Dependency download failed: $item" }
    }
    $zip = [IO.Compression.ZipFile]::OpenRead($path)
    try {
        $entry = $zip.Entries | Where-Object { $_.FullName -like '*.nuspec' } | Select-Object -First 1
        $reader = New-Object IO.StreamReader($entry.Open())
        try { [xml]$spec = $reader.ReadToEnd() } finally { $reader.Dispose() }
        $groups = @($spec.package.metadata.dependencies.group)
        if ($groups.Count -and $null -ne $groups[0]) {
            $group = $groups | Where-Object { $_.targetFramework -eq 'net8.0' } | Select-Object -First 1
            if (!$group) { $group = $groups | Where-Object { $_.targetFramework -eq 'net6.0' } | Select-Object -First 1 }
            if (!$group) { $group = $groups | Where-Object { $_.targetFramework -match 'Standard2\.[01]' } | Select-Object -Last 1 }
            if (!$group) { $group = $groups | Where-Object { !$_.targetFramework } | Select-Object -First 1 }
            $deps = @($group.dependency)
        } else { $deps = @($spec.package.metadata.dependencies.dependency) }
        foreach ($dep in $deps) {
            if (!$dep.id) { continue }
            $version = ([string]$dep.version).Trim('[',']','(',')').Split(',')[0].Trim()
            $queue.Enqueue("$($dep.id)|$version")
        }
    } finally { $zip.Dispose() }
}
