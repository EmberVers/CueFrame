# Only the manual GitHub workflow publishes. A normal Dev push never releases.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
Set-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
$repo = 'EmberVers/CueFrame'
if ($env:GITHUB_ACTIONS -ne 'true' -or $env:GITHUB_REPOSITORY -cne $repo -or
    $env:GITHUB_EVENT_NAME -ne 'workflow_dispatch' -or $env:GITHUB_REF -cne 'refs/heads/Dev' -or
    (git rev-parse HEAD) -ne $env:GITHUB_SHA) { throw 'Publish from the Dev workflow only.' }
$info = gh api "repos/$repo" | ConvertFrom-Json
if ($info.id -ne 1495126172 -or $info.owner.type -ne 'User' -or $info.private) { throw 'Unexpected publication target.' }
$v = (Get-Content -Raw -Encoding UTF8 plugin/plugin.json | ConvertFrom-Json).version
if ($v -cnotmatch '^(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}(\.[1-9][0-9]{0,4})?\z' -or
    ($v.Split('.') | Where-Object { [int]$_ -gt 65535 }) -or
    (Get-Item plugin/bin/CueFrame.exe).VersionInfo.ProductVersion -cne $v) {
  throw 'Unverified version.'
}
$tag = "v$v"
$zip = "CueFrame-$v-win-x64.zip"
$sum = 'SHA256SUMS.txt'
$latest = gh api "repos/$repo/releases/latest" | ConvertFrom-Json
if ([version]$latest.tag_name.TrimStart('v') -ge [version]$v) { throw "Already published $tag or newer." }
$expected = (Get-FileHash "dist/$zip").Hash.ToLowerInvariant()
if ((Get-Content -LiteralPath "dist/$sum" -Raw).Trim() -cne "$expected  $zip") { throw 'ZIP changed after validation.' }

# No generated cache, local fonts or other paths can enter a version bump.
git config user.name 'github-actions[bot]'
git config user.email '41898282+github-actions[bot]@users.noreply.github.com'
git add -- CMakeLists.txt plugin/plugin.json
if (git diff --cached --name-only) { git commit -m "Release CueFrame $v" -- CMakeLists.txt plugin/plugin.json }
git diff --exit-code -- .
$commit = git rev-parse HEAD
if (git tag --list $tag) {
  if ((git rev-list -1 $tag) -ne $commit) { throw 'This tag already points to a different build.' }
} else {
  git tag -a $tag -m "CueFrame $v" $commit
}
git push --atomic origin 'HEAD:refs/heads/Dev' 'HEAD:refs/heads/Release' "refs/tags/$tag"

function Get-CueFrameRelease {
  gh api "repos/$repo/releases?per_page=100" | ConvertFrom-Json |
    ForEach-Object { $_ } | Where-Object { $_.tag_name -ceq $tag } | Select-Object -First 1
}
$entry = Get-CueFrameRelease
$title = "CueFrame $v"
$note = $env:RELEASE_NOTES
if (!$note) { $note = "查看[本次代码变化](https://github.com/$repo/compare/$($latest.tag_name)...$tag)。" }
$upgrade = if (([version]$v).Revision -gt 0) {
  '0.5.6 及更早版本无法识别四段版本号。请完成当前操作后，按上面的步骤手动安装本次更新。'
} else {
  '从 0.5.0 起，有新版本时点击气泡左侧的下载箭头即可更新。也可以在「设置 → 更新」中手动检查。'
}
$body = @(
  $note, '',
  '## Windows x64',
  ("下载 [$zip](https://github.com/$repo/releases/download/$tag/$zip)，完整解压后双击 " + '`Install.cmd`。支持标准 MCP 和 CLI，无需 Codex。'),
  '',
  $upgrade,
  '',
  '0.4.x 及更早版本需手动升级一次。完成录制后从托盘退出，再使用新版安装入口。Codex 专用面板可按仓库说明另行接入。',
  '',
  '应用尚未做 Windows 代码签名。SHA256SUMS.txt 可用于核对下载内容。'
)
$notes = Join-Path $PWD 'dist/release-notes.md'
[IO.File]::WriteAllLines($notes, [string[]]$body)
if ($entry) {
  if (!$entry.draft -or $entry.name -cne $title -or $entry.target_commitish -ne $commit -or
      $entry.author.login -ne 'github-actions[bot]') { throw 'Refusing to change a different release.' }
  gh release upload $tag "dist/$zip" "dist/$sum" --repo $repo --clobber
  gh release edit $tag --notes-file $notes --repo $repo
} else {
  gh release create $tag "dist/$zip" "dist/$sum" --repo $repo --draft --verify-tag --target $commit --title $title --notes-file $notes
}
$id = & "$PSScriptRoot/verify-draft.ps1" -Tag $tag -Commit $commit -AssetDir (Join-Path $PWD 'dist')
gh api --method PATCH "repos/$repo/releases/$id" -F draft=false -f make_latest=true --jq '.html_url'
$url = "https://github.com/$repo/releases/tag/$tag"
Write-Output $url
Add-Content -LiteralPath $env:GITHUB_STEP_SUMMARY -Value "[$title]($url) · SHA-256 $expected"
