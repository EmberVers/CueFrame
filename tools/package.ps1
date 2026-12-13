[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.IO.Compression
$manifest=Get-Content -LiteralPath plugin/plugin.json -Raw -Encoding UTF8 | ConvertFrom-Json
if ((Get-Item -LiteralPath plugin/bin/CueFrame.exe).VersionInfo.ProductVersion -ne $manifest.version) {
  throw "Plugin manifest and application versions must match."
}
$files = @(
  '.agents/plugins/marketplace.json','plugin/mcp.json','plugin/plugin.json',
  'plugin/skills/cueframe/SKILL.md','plugin/assets/icon.svg','plugin/assets/json-license.txt',
  'plugin/assets/webview2-LICENSE.txt','plugin/assets/webview2-NOTICE.txt',
  'plugin/bin/CueFrame.exe','plugin/ui/Index.html','plugin/ui/style.css','plugin/ui/app.js',
  'plugin/ui/view.js','plugin/ui/gate.js','plugin/ui/gate.css','plugin/assets/gate-source.json',
  'Install.cmd','tools/install.ps1','README.md','docs/selection.png'
)
New-Item -ItemType Directory -Path dist -Force | Out-Null
$target=Join-Path $PWD "dist\CueFrame-$($manifest.version)-win-x64.zip"
$fileStream=[IO.File]::Open($target,[IO.FileMode]::Create,[IO.FileAccess]::ReadWrite)
try {
  $zip=[IO.Compression.ZipArchive]::new($fileStream,[IO.Compression.ZipArchiveMode]::Create)
  try {
    foreach($path in $files) {
      $item=Get-Item -LiteralPath $path
      [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip,$item.FullName,$path) | Out-Null
    }
  }finally{$zip.Dispose()}
}finally{$fileStream.Dispose()}
Get-FileHash -LiteralPath $target | Format-List
