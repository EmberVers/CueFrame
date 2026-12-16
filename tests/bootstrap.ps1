# Offline verification. Replace transport and process launch in memory, never in the checkout.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$path = Join-Path $root 'tools/bootstrap.ps1'
if ([IO.File]::ReadAllBytes($path) | Where-Object { $_ -gt 127 }) { throw 'bootstrap.ps1 must stay ASCII.' }
$source = [IO.File]::ReadAllText($path)
$errors = $tokens = $null
$tree = [Management.Automation.Language.Parser]::ParseInput($source, [ref]$tokens, [ref]$errors)
if ($errors) { throw $errors[0] }
$mocks = $tree.FindAll({
    param($item)
    $item -is [Management.Automation.Language.FunctionDefinitionAst] -and
        $item.Name -in 'Read-CueFrameResponse', 'Install-CueFramePackage'
}, $false)
if ($mocks.Count -ne 2) { throw 'Expected bootstrap boundaries were not found.' }
foreach ($mock in $mocks) { $source = $source.Replace($mock.Extent.Text, '') }
if ($source -match 'GetAsync|\.Start\(') { throw 'Unexpected network or launch path in verification.' }
$check = [scriptblock]::Create($source)
$origin = 'https://github.com/EmberVers/CueFrame/releases'
$cdn = 'https://release-assets.githubusercontent.com/test/'
$fixture = @{ version = '0.5.6'; redirect = $cdn; hash = '0' * 64; bytes = [byte[]]@(1,2,3) }
function Read-CueFrameResponse([string]$Address, [int]$Limit) {
    $asset = "CueFrame-$($fixture.version)-win-x64.zip"
    $tag = "$origin/download/v$($fixture.version)"
    switch -CaseSensitive ($Address) {
        "$origin/latest/download/SHA256SUMS.txt" { return @{ redirect = "$tag/SHA256SUMS.txt" } }
        "$tag/SHA256SUMS.txt" { return @{ redirect = $fixture.redirect + 'checksum' } }
        "$tag/$asset" { return @{ redirect = $fixture.redirect + 'archive' } }
        "${cdn}checksum" {
            $line = "$($fixture.hash)  $asset" + $fixture.extra + [char]10
            return @{ bytes = [Text.Encoding]::ASCII.GetBytes($line) }
        }
        "${cdn}archive" { return @{ bytes = $fixture.bytes } }
        default { throw 'Wrong asset URL.' }
    }
}
function Install-CueFramePackage { throw 'VerifyOnly attempted installation.' }
function Assert-CueFrameFailure([string]$Reason) {
    try { & $check -VerifyOnly } catch {
        if ($_.Exception.Message -notmatch $Reason) { throw }
        return
    }
    throw "Expected failure: $Reason"
}
foreach ($invalid in @('0.5.5','0.5.6.0','0.5.6.01','0.5.6.65536','0.5.6.1.2','01.0.0','0.65536.0','0.5')) {
    $fixture.version = $invalid
    Assert-CueFrameFailure 'not a supported release'
}
$fixture.version = '0.5.6'
$fixture.redirect = 'https://release-assets.githubusercontent.com.example.org/'
Assert-CueFrameFailure 'Unexpected GitHub asset redirect'
$fixture.redirect = $cdn
$fixture.extra = '  not-a-second-asset'
Assert-CueFrameFailure 'Invalid SHA256SUMS'
$fixture.extra = ''
foreach ($valid in @('0.5.6','0.5.6.1','0.5.6.65535')) {
    $fixture.version = $valid
    Assert-CueFrameFailure 'ZIP checksum mismatch'
}

$exe = Join-Path $root 'plugin/bin/CueFrame.exe'
$version = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
if ([version]$version -lt [version]'0.5.6') { throw 'Build CueFrame 0.5.6 or later before this test.' }
$fixture.version = $version
$files = Get-Content -LiteralPath "$root/tools/package-files.txt"
function Set-CueFrameFixture([string]$Replacement) {
    $memory = [IO.MemoryStream]::new()
    try {
        $archive = [IO.Compression.ZipArchive]::new($memory, [IO.Compression.ZipArchiveMode]::Create, $true)
        foreach ($name in $files) {
            $entry = if ($Replacement -and $name -ceq 'README.md') { $Replacement } else { $name }
            $file = $archive.CreateEntry($entry).Open()
            try {
                if ($name -ceq 'plugin/bin/CueFrame.exe') { $data = [IO.File]::ReadAllBytes($exe) }
                elseif ($name -ceq 'plugin/plugin.json') {
                    $meta = @{ name = 'cueframe'; version = $version } | ConvertTo-Json
                    $data = [Text.Encoding]::UTF8.GetBytes($meta)
                } else { $data = [byte[]]@(65) }
                $file.Write($data, 0, $data.Length)
            } finally { $file.Dispose() }
        }
        $archive.Dispose()
        $fixture.bytes = $memory.ToArray()
        $memory.Position = 0
        $fixture.hash = (Get-FileHash -InputStream $memory).Hash.ToLowerInvariant()
    } finally { $memory.Dispose() }
}
foreach ($unsafe in @('../other.txt', 'plugin/plugin.json')) {
    Set-CueFrameFixture $unsafe
    Assert-CueFrameFailure 'Invalid package entry'
}
Set-CueFrameFixture ''
$fixture.version = '65535.0.0'
Assert-CueFrameFailure 'package version does not match'
$fixture.version = $version
$result = & $check -VerifyOnly | ConvertFrom-Json
if (!$result.ok -or !$result.verified -or $result.version -cne $version -or $result.sha256 -cne $fixture.hash) {
    throw 'VerifyOnly did not confirm the expected package.'
}
Write-Output "PASS: PowerShell $($PSVersionTable.PSVersion) verified CueFrame $version offline without installation."
