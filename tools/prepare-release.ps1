# A local run only builds and tests the checked-in version. Automatic version
# edits belong to the CI checkout, never to a registered developer marketplace.
[CmdletBinding()]
param([string]$Version, [switch]$Auto)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
Set-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
$manifest = Get-Content -Raw -Encoding UTF8 plugin/plugin.json | ConvertFrom-Json
$current = $manifest.version
$cmake = [IO.File]::ReadAllText((Resolve-Path CMakeLists.txt))
$project = "project(CueFrame VERSION $current LANGUAGES"
if (!$cmake.Contains($project)) { throw 'Mismatched plugin and CMake versions.' }

if ($Auto) {
  if ($env:GITHUB_ACTIONS -ne 'true' -or $env:GITHUB_REPOSITORY -cne 'EmberVers/CueFrame' -or
      $env:GITHUB_REF -cne 'refs/heads/Dev' -or (git rev-parse HEAD) -ne $env:GITHUB_SHA -or
      (git status --porcelain)) { throw 'Automatic versioning requires a clean Dev workflow checkout.' }
  if (!$Version) {
    $Version = $current
    if (git tag --list "v$current") {
      $v = [version]$current
      if ((git rev-list -1 "v$current") -eq $env:GITHUB_SHA) {
        throw 'Dev is already tagged. Specify the version explicitly to retry a draft.'
      }
      $Version = "$($v.Major).$($v.Minor).$($v.Build + 1)"
    }
  }
} elseif ($Version -and $Version -cne $current) {
  throw 'Select the version in the release workflow.'
} else {
  $Version = $current
}
if ($Version -cnotmatch '^(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\.(0|[1-9][0-9]{0,4})\z' -or
    [version]$Version -lt [version]$current -or [version]$Version -le [version]'0.0.0' -or
    ($Version.Split('.') | Where-Object { [int]$_ -gt 65535 })) { throw "Invalid release version: $Version" }
if ($current -cne $Version) {
  [IO.File]::WriteAllText((Resolve-Path CMakeLists.txt), $cmake.Replace($project, "project(CueFrame VERSION $Version LANGUAGES"))
}
& "$PSScriptRoot/build.ps1" -Checks
if ((Get-Item plugin/bin/CueFrame.exe).VersionInfo.ProductVersion -cne $Version) { throw 'Wrong executable version' }
if ($current -cne $Version) {
  $path = (Resolve-Path plugin/plugin.json).Path
  $json = [IO.File]::ReadAllText($path).Replace('"version": "'+$current+'"', '"version": "'+$Version+'"')
  if (($json | ConvertFrom-Json).version -cne $Version) { throw 'Could not set plugin version.' }
  [IO.File]::WriteAllText($path, $json)
}
& node --check plugin/ui/app.js
& node --check plugin/ui/view.js
& "$PSScriptRoot/package.ps1"
& python -X utf8 tests/updates.py
$zip = "CueFrame-$Version-win-x64.zip"
$hash = (Get-FileHash -LiteralPath "dist/$zip" -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText((Join-Path $PWD 'dist/SHA256SUMS.txt'), "$hash  $zip"+[char]10)
Write-Output "Verified $zip ($hash)"
