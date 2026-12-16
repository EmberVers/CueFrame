# Local opt-in only. Neither the flag nor the candidate is part of a release.
[CmdletBinding()]
param([ValidateSet('Status','Enable','Disable','Publish')][string]$Action = 'Status')
$ErrorActionPreference = 'Stop'
if (!$env:LOCALAPPDATA -or ![IO.Path]::IsPathFullyQualified($env:LOCALAPPDATA)) {
    throw 'A local application data directory is required.'
}
$root = Split-Path -Parent $PSScriptRoot
$channel = Join-Path $env:LOCALAPPDATA 'CueFrame/Updates/Development'
$flag = Join-Path $channel 'enabled'
$offer = Join-Path $channel 'latest.json'

function Assert-CueFramePlainPath([string]$Path) {
    $item = Get-Item -Force -LiteralPath $Path -ErrorAction SilentlyContinue
    if ($item -and ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Refusing a redirected path: $Path"
    }
}
function Write-CueFrameAtomic([string]$Path, [byte[]]$Bytes) {
    Assert-CueFramePlainPath $Path
    $tmp = Join-Path $channel ([guid]::NewGuid().ToString('N') + '.tmp')
    try {
        [IO.File]::WriteAllBytes($tmp, $Bytes)
        [IO.File]::Move($tmp, $Path, $true)
    } finally {
        if ([IO.File]::Exists($tmp)) { [IO.File]::Delete($tmp) }
    }
}
function Read-CueFrameCandidate {
    $manifest = Get-Content -LiteralPath "$root/plugin/plugin.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    $v = $manifest.version
    if ($manifest.name -cne 'cueframe' -or $v -cnotmatch '^(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}(\.[1-9][0-9]{0,4})?\z' -or
        [version]$v -le [version]'0.0.0' -or ($v.Split('.') | Where-Object { [int]$_ -gt 65535 }) -or
        (Get-Item -LiteralPath "$root/plugin/bin/CueFrame.exe").VersionInfo.ProductVersion -cne $v) {
        throw 'Build and verify the matching CueFrame version first.'
    }
    $name = "CueFrame-$v-win-x64.zip"
    $file = Join-Path $root "dist/$name"
    $proof = Join-Path $root 'dist/SHA256SUMS.txt'
    foreach ($p in @("$root/dist", $file, $proof)) { Assert-CueFramePlainPath $p }
    $size = (Get-Item -LiteralPath $file).Length
    if (!$size -or $size -gt 16MB) { throw 'Invalid candidate size.' }
    $bytes = [IO.File]::ReadAllBytes($file)
    $stream = [IO.MemoryStream]::new($bytes, $false)
    try {
        $hash = (Get-FileHash -InputStream $stream -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($bytes.Length -ne $size -or [IO.File]::ReadAllText($proof).TrimEnd("`r","`n") -cne "$hash  $name") {
            throw 'The local ZIP differs from the verified build.'
        }
        $stream.Position = 0
        $zip = [IO.Compression.ZipArchive]::new($stream, [IO.Compression.ZipArchiveMode]::Read)
        try {
            foreach ($part in @('plugin/plugin.json', 'plugin/bin/CueFrame.exe')) {
                $entry = $zip.GetEntry($part)
                $local = Join-Path $root $part
                if (!$entry -or $entry.Length -ne (Get-Item -LiteralPath $local).Length) { throw "Wrong $part" }
                $inputStream = $entry.Open()
                try {
                    if ((Get-FileHash -InputStream $inputStream).Hash -cne (Get-FileHash -LiteralPath $local).Hash) {
                        throw "Mismatched $part"
                    }
                } finally { $inputStream.Dispose() }
            }
        } finally { $zip.Dispose() }
    } finally { $stream.Dispose() }
    return @{ bytes = $bytes; info = [ordered]@{ version = $v; sha256 = $hash; size = $bytes.Length } }
}

if ($Action -eq 'Publish' -and ($env:CI -or $env:GITHUB_ACTIONS)) { return }
foreach ($p in @($env:LOCALAPPDATA, "$env:LOCALAPPDATA/CueFrame", "$env:LOCALAPPDATA/CueFrame/Updates",
                 $channel, $flag)) { Assert-CueFramePlainPath $p }
$enabled = [IO.File]::Exists($flag) -and (Get-Item -LiteralPath $flag).Length -eq 1 -and
           [IO.File]::ReadAllBytes($flag)[0] -eq 49
switch ($Action) {
    'Status' { [pscustomobject]@{ enabled = $enabled }; return }
    'Enable' {
        [void][IO.Directory]::CreateDirectory($channel)
        Write-CueFrameAtomic $flag ([byte[]]@(49))
        return
    }
    'Disable' {
        if ([IO.File]::Exists($flag)) { [IO.File]::Delete($flag) }
        return
    }
}
if (!$enabled) { return }
$candidate = Read-CueFrameCandidate
$info = $candidate.info
$lockPath = Join-Path $channel 'publish.lock'
Assert-CueFramePlainPath $lockPath
$lock = [IO.File]::Open($lockPath, 'OpenOrCreate', 'Write', 'None')
try {
    Assert-CueFramePlainPath $offer
    if ([IO.File]::Exists($offer)) {
        $prior = [IO.File]::ReadAllText($offer) | ConvertFrom-Json
        if ([version]$prior.version -gt [version]$info.version) { throw 'Refusing a local downgrade.' }
    }
    # Commit the manifest last. A reader holding the old offer can still open its archive.
    Write-CueFrameAtomic (Join-Path $channel ($info.sha256 + '.zip')) $candidate.bytes
    Write-CueFrameAtomic $offer ([Text.Encoding]::UTF8.GetBytes(($info | ConvertTo-Json -Compress)))
    Write-Output "Local CueFrame candidate $($info.version) is ready."
} finally { $lock.Dispose() }
