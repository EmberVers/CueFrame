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
$files = @(Get-Content -LiteralPath tools/package-files.txt -Encoding UTF8)
if (($files.Count -ne ($files | Sort-Object -Unique).Count) -or
    ($files | Where-Object { $_ -notmatch '^[a-zA-Z0-9./_-]+$' -or $_ -match '(^/|\.\.|/fonts/|\.deps/)' })) {
  throw "Invalid CueFrame package file list."
}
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
