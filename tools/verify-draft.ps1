# Read-only. GitHub can return the previous release list or a partial asset
# list just after uploading. Resolve the draft once, then poll that exact ID.
[CmdletBinding()]
param(
  [Parameter(Mandatory)][string]$Tag,
  [Parameter(Mandatory)][string]$Commit,
  [Parameter(Mandatory)][string]$AssetDir
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if ($Tag -cnotmatch '^v(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}(\.[1-9][0-9]{0,4})?\z' -or
    ($Tag.Substring(1).Split('.') | Where-Object { [int]$_ -gt 65535 }) -or $Commit -cnotmatch '^[0-9a-f]{40}\z') {
  throw 'Invalid release identity.'
}
$repo = 'EmberVers/CueFrame'
$version = $Tag.Substring(1)
$zip = "CueFrame-$version-win-x64.zip"
$sum = 'SHA256SUMS.txt'
$expected = @{}
foreach ($name in $zip,$sum) {
  $expected[$name] = (Get-FileHash -LiteralPath (Join-Path $AssetDir $name)).Hash.ToLowerInvariant()
}
if ((Get-Content -Raw -LiteralPath (Join-Path $AssetDir $sum)).Trim() -cne "$($expected[$zip])  $zip") {
  throw 'Incorrect local checksum file.'
}
$draftId = 0
for ($i=0; $i -lt 12; $i++) {
  if ($i) { Start-Sleep -Seconds ([Math]::Min(5,$i)) }
  if (!$draftId) {
    $entries = gh api "repos/$repo/releases?per_page=100" --header 'Cache-Control: no-cache' | ConvertFrom-Json
    $draft = @($entries | Where-Object { $_.tag_name -ceq $Tag })
    if (!$draft.Count) { continue }
    if ($draft.Count -ne 1) { throw 'Ambiguous release tag.' }
    $draftId = [long]$draft[0].id
  }
  $item = gh api "repos/$repo/releases/$draftId" --header 'Cache-Control: no-cache' | ConvertFrom-Json
  if (!$item.draft -or $item.prerelease -or $item.id -ne $draftId -or $item.tag_name -cne $Tag -or
      $item.name -cne "CueFrame $version" -or $item.target_commitish -cne $Commit -or
      $item.author.login -cne 'github-actions[bot]') { throw 'Unexpected draft, refusing publication.' }
  $complete = @($item.assets).Count -eq 2
  foreach ($name in $expected.Keys) {
    $asset = @($item.assets | Where-Object { $_.name -ceq $name })
    if ($asset.Count -ne 1 -or $asset[0].state -ne 'uploaded' -or
        $asset[0].digest -cne ('sha256:'+$expected[$name])) { $complete = $false }
  }
  if ($complete) { return $draftId }
}
throw 'The draft did not converge to the verified ZIP and SHA256SUMS.txt. It remains unpublished.'
