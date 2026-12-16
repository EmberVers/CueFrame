# Standalone Windows installer for a source checkout or a downloaded copy of this file.
# No local checkout, agent, build tools, or elevated permissions are required.
[CmdletBinding()]
param([switch]$VerifyOnly)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Net.Http
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

function Read-CueFrameResponse([string]$Address, [int]$Limit) {
    $handler = [Net.Http.HttpClientHandler]::new()
    $handler.AllowAutoRedirect = $false
    $handler.UseCookies = $false
    $client = [Net.Http.HttpClient]::new($handler)
    $reply = $null
    try {
        $client.DefaultRequestHeaders.UserAgent.ParseAdd('CueFrame/Windows')
        $client.MaxResponseContentBufferSize = $Limit
        $reply = $client.GetAsync($Address).GetAwaiter().GetResult()
        if ([int]$reply.StatusCode -in 301,302,307,308) {
            return @{ redirect = $reply.Headers.Location.AbsoluteUri }
        }
        if ([int]$reply.StatusCode -ne 200) { throw "GitHub download failed (HTTP $([int]$reply.StatusCode))." }
        return @{ bytes = $reply.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult() }
    } finally {
        if ($reply) { $reply.Dispose() }
        $client.Dispose()
    }
}

function Read-CueFrameAsset([string]$Address, [int]$Limit) {
    $reply = Read-CueFrameResponse $Address $Limit
    if ($reply.redirect) {
        if ($reply.redirect -cnotmatch '^https://(release-assets|objects)\.githubusercontent\.com/') {
            throw 'Unexpected GitHub asset redirect.'
        }
        $reply = Read-CueFrameResponse $reply.redirect $Limit
    }
    if (!$reply.bytes.Length -or $reply.bytes.Length -gt $Limit) { throw 'Invalid GitHub asset.' }
    return ,$reply.bytes
}

function Expand-CueFramePackage([byte[]]$Bytes, [string]$Hash, [string]$Version, [string]$Folder) {
    # Keep in sync with tools/package-files.txt. Only these literal paths can be written.
    $files = @(
        '.agents/plugins/marketplace.json', 'plugin/mcp.json', 'plugin/plugin.json',
        'plugin/skills/cueframe/SKILL.md', 'plugin/assets/icon.svg', 'plugin/assets/json-license.txt',
        'plugin/assets/miniz-license.txt', 'plugin/assets/webview2-LICENSE.txt', 'plugin/assets/webview2-NOTICE.txt',
        'plugin/bin/CueFrame.exe', 'plugin/ui/Index.html', 'plugin/ui/style.css', 'plugin/ui/app.js',
        'plugin/ui/view.js', 'plugin/ui/gate.js', 'plugin/ui/gate.css', 'plugin/assets/gate-source.json',
        'Install.cmd', 'tools/install.ps1', 'README.md', 'docs/selection.png'
    )
    $stream = [IO.MemoryStream]::new($Bytes, $false)
    $zip = $null
    try {
        if ((Get-FileHash -InputStream $stream -Algorithm SHA256).Hash -ne $Hash) {
            throw 'CueFrame ZIP checksum mismatch.'
        }
        $stream.Position = 0
        $zip = [IO.Compression.ZipArchive]::new($stream, [IO.Compression.ZipArchiveMode]::Read)
        if ($zip.Entries.Count -ne $files.Count) { throw 'Unexpected CueFrame package layout.' }
        $total = 0
        foreach ($name in $files) {
            $entry = $zip.GetEntry($name)
            if (!$entry -or !$entry.Length -or $entry.Length -gt 16MB) { throw "Invalid package entry: $name" }
            $total += $entry.Length
            if ($total -gt 48MB) { throw 'CueFrame package exceeds the unpacked size limit.' }
            $dest = [IO.Path]::Combine($Folder, $name)
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $dest)
        }
    } finally {
        if ($zip) { $zip.Dispose() }
        $stream.Dispose()
    }
    $meta = [IO.File]::ReadAllText("$Folder/plugin/plugin.json") | ConvertFrom-Json
    $exe = [IO.Path]::Combine($Folder, 'plugin\bin\CueFrame.exe')
    if ($meta.name -cne 'cueframe' -or $meta.version -cne $Version -or
        [Diagnostics.FileVersionInfo]::GetVersionInfo($exe).ProductVersion -cne $Version) {
        throw 'CueFrame package version does not match the release tag.'
    }
    return $exe
}

function Install-CueFramePackage([string]$Exe) {
    # GUI executables do not reliably wait or inherit stdout in Windows PowerShell.
    $process = [Diagnostics.Process]::new()
    try {
        $process.StartInfo.FileName = $Exe
        $process.StartInfo.WorkingDirectory = [IO.Path]::GetDirectoryName($Exe)
        $process.StartInfo.Arguments = '--cli install'
        $process.StartInfo.UseShellExecute = $false
        $process.StartInfo.CreateNoWindow = $true
        $process.StartInfo.RedirectStandardOutput = $true
        $process.StartInfo.StandardOutputEncoding = [Text.Encoding]::UTF8
        [void]$process.Start()
        $line = $process.StandardOutput.ReadToEnd().TrimEnd("`r", "`n")
        $process.WaitForExit()
        Write-Output $line
        if ($process.ExitCode -ne 0) { exit $process.ExitCode }
        $result = $line | ConvertFrom-Json
        if ($result.ok -isnot [bool] -or !$result.ok) { exit 1 }
    } finally { $process.Dispose() }
}

$base = 'https://github.com/EmberVers/CueFrame/releases'
$latest = Read-CueFrameResponse "$base/latest/download/SHA256SUMS.txt" 16KB
$prefix = [regex]::Escape("$base/download/v")
if (!$latest.redirect -or $latest.redirect -cnotmatch ("^" + $prefix + '([0-9.]+)/SHA256SUMS\.txt\z')) {
    throw 'Expected a tagged CueFrame release from GitHub.'
}
$version = $Matches[1]
if ($version -cnotmatch '^(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}(\.[1-9][0-9]{0,4})?\z' -or
    ($version.Split('.') | Where-Object { [int]$_ -gt 65535 }) -or [version]$version -lt [version]'0.5.6') {
    throw "CueFrame $version is not a supported release. Version 0.5.6 or later is required."
}
$asset = "CueFrame-$version-win-x64.zip"
$sum = [Text.Encoding]::ASCII.GetString((Read-CueFrameAsset $latest.redirect 16KB))
if ($sum -cnotmatch ('^([a-f0-9]{64})  ' + [regex]::Escape($asset) + '(\r?\n)?\z')) {
    throw "Invalid SHA256SUMS.txt for $asset."
}
$hash = $Matches[1]
$bytes = Read-CueFrameAsset "$base/download/v$version/$asset" 16MB
$temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$name = 'CueFrame-' + [guid]::NewGuid().ToString('N')
$folder = [IO.Path]::Combine($temp, $name)
[void](New-Item -ItemType Directory -Path $folder)
try {
    $binary = Expand-CueFramePackage $bytes $hash $version $folder
    if ($VerifyOnly) {
        [ordered]@{ ok = $true; verified = $true; version = $version; sha256 = $hash } | ConvertTo-Json -Compress
    } else {
        Install-CueFramePackage $binary
    }
} finally {
    $path = [IO.Path]::GetFullPath($folder)
    if ($path -eq [IO.Path]::Combine($temp, $name)) { [IO.Directory]::Delete($path, $true) }
}
