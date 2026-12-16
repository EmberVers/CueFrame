# Uses the built executable only as data. Never start a process or register a real update.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$temp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$name = 'cueframe-channel-' + [guid]::NewGuid().ToString('N')
$box = Join-Path $temp $name
$oldData, $oldCI, $oldActions = $env:LOCALAPPDATA, $env:CI, $env:GITHUB_ACTIONS
function Assert-CueFrameResult($ok, $reason) { if (!$ok) { throw $reason } }
function Assert-CueFrameRejected($operation) {
    try { & $operation } catch { return }
    throw 'Unexpectedly accepted a bad candidate.'
}
try {
    $env:CI = $env:GITHUB_ACTIONS = $null
    $env:LOCALAPPDATA = Join-Path $box 'Local'
    foreach ($dir in @('Local', 'tools', 'dist', 'plugin/bin')) {
        [void][IO.Directory]::CreateDirectory((Join-Path $box $dir))
    }
    $scriptPath = Join-Path $box 'tools/local-channel.ps1'
    Copy-Item -LiteralPath "$root/tools/local-channel.ps1" -Destination $scriptPath
    $feed = "$env:LOCALAPPDATA/CueFrame/Updates/Development"
    $offer = "$feed/latest.json"
    & $scriptPath -Action Publish
    Assert-CueFrameResult (!(Test-Path -LiteralPath $feed)) 'Publishing enabled the channel by default.'
    & $scriptPath -Action Enable
    Assert-CueFrameResult ((& $scriptPath).enabled -and !(Test-Path -LiteralPath $offer)) 'Enable created an update.'
    Assert-CueFrameRejected { & $scriptPath -Action Publish }
    $binary = "$root/plugin/bin/CueFrame.exe"
    $v = (Get-Item -LiteralPath $binary).VersionInfo.ProductVersion
    Copy-Item -LiteralPath $binary -Destination "$box/plugin/bin/CueFrame.exe"
    $manifest = "$box/plugin/plugin.json"
    [IO.File]::WriteAllText($manifest, (@{ name='cueframe'; version=$v } | ConvertTo-Json))
    $zipName = "CueFrame-$v-win-x64.zip"
    $archive = "$box/dist/$zipName"
    [IO.Compression.ZipFile]::CreateFromDirectory("$box/plugin", $archive, 'Fastest', $true)
    $hash = (Get-FileHash -LiteralPath $archive).Hash.ToLowerInvariant()
    $proof = "$box/dist/SHA256SUMS.txt"
    [IO.File]::WriteAllText($proof, "$hash  $zipName"+[char]10)
    $env:CI = 'true'
    & $scriptPath -Action Publish
    Assert-CueFrameResult (!(Test-Path -LiteralPath $offer)) 'CI published a local update.'
    $env:CI = $null
    & $scriptPath -Action Publish
    $data = [IO.File]::ReadAllText($offer)
    $info = $data | ConvertFrom-Json
    Assert-CueFrameResult (([IO.File]::ReadAllBytes($offer)[0] -eq 123) -and
        ($info.PSObject.Properties.Name -join ',') -ceq 'version,sha256,size' -and $info.version -ceq $v -and
        $info.sha256 -ceq $hash -and $info.size -eq (Get-Item -LiteralPath $archive).Length -and
        (Get-FileHash -LiteralPath "$feed/$hash.zip").Hash -eq $hash) 'Invalid manifest or ZIP.'
    [IO.File]::WriteAllText($offer, ($data.Replace($v, '65535.65535.65535')))
    Assert-CueFrameRejected { & $scriptPath -Action Publish }
    [IO.File]::WriteAllText($offer, $data)
    [IO.File]::AppendAllText($manifest, ' ')
    Assert-CueFrameRejected { & $scriptPath -Action Publish }
    [IO.File]::AppendAllText($archive, 'tamper')
    Assert-CueFrameRejected { & $scriptPath -Action Publish }
    Assert-CueFrameResult ([IO.File]::ReadAllText($offer) -ceq $data) 'A failed publication changed the offer.'
    & $scriptPath -Action Disable
    & $scriptPath -Action Publish
    Assert-CueFrameResult (!(& $scriptPath).enabled -and [IO.File]::ReadAllText($offer) -ceq $data) 'Disable failed.'
    if ($IsWindows) {
        $env:LOCALAPPDATA = Join-Path $box 'JunctionProfile'
        [void][IO.Directory]::CreateDirectory($env:LOCALAPPDATA)
        $link = Join-Path $env:LOCALAPPDATA 'CueFrame'
        [void](New-Item -ItemType Junction -Path $link -Target "$box/Local/CueFrame")
        try {
            Assert-CueFrameRejected { & $scriptPath -Action Enable }
            Assert-CueFrameResult (!(Test-Path -LiteralPath "$feed/enabled")) 'Wrote through a junction.'
        } finally { [IO.Directory]::Delete($link) }
    }
    Write-Output 'PASS: isolated local opt-in, CI, manifest, ZIP integrity, downgrade, disable and redirection.'
} finally {
    $env:LOCALAPPDATA, $env:CI, $env:GITHUB_ACTIONS = $oldData, $oldCI, $oldActions
    $path = [IO.Path]::GetFullPath($box)
    if ($path -eq [IO.Path]::Combine($temp, $name) -and (Test-Path -LiteralPath $path)) {
        Remove-Item -LiteralPath $path -Recurse -Force
    }
}
