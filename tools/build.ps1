[CmdletBinding()]
param([switch]$Checks)
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) {throw 'Install Visual Studio with Desktop Development for C++ and Windows SDK.'}
$cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (!(Test-Path -LiteralPath $cmake)) { $cmake = (Get-Command cmake.exe).Source }
New-Item -ItemType Directory -Path .deps -Force | Out-Null
function Get-VerifiedDependency($Uri, $Path, $Hash) {
  if (!(Test-Path -LiteralPath $Path)) {
    & curl.exe -fsSL --retry 3 --proto '=https' $Uri -o $Path
    if ($LASTEXITCODE) {throw "Download failed for $Uri"}
  }
  if ((Get-FileHash -LiteralPath $Path).Hash -ne $Hash) {throw "Hash mismatch for $Path"}
}
Get-VerifiedDependency 'https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp' '.deps/json.hpp' 'AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63'
Get-VerifiedDependency 'https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4370.26/microsoft.web.webview2.1.0.4370.26.nupkg' '.deps/webview2.zip' '1C0DACAC84B70109B3FD42F90C53A0BA942ABC3A87590D7A4E0CCD86E4A06CF4'
Get-VerifiedDependency 'https://github.com/richgel999/miniz/releases/download/3.1.2/miniz-3.1.2.zip' '.deps/miniz-3.1.2.zip' 'F0446D863F9C19926AD9483C523FDC42E42B8D4A6A431D27E09D49C79A140D9A'
if (!(Test-Path -LiteralPath '.deps/miniz-3.1.2/miniz.c')) {
  Expand-Archive -LiteralPath .deps/miniz-3.1.2.zip -DestinationPath .deps/miniz-3.1.2 -Force
}
if ((Get-Content -LiteralPath '.deps/miniz-3.1.2/LICENSE' -Raw).Replace("`r`n","`n") -cne
    (Get-Content -LiteralPath 'plugin/assets/miniz-license.txt' -Raw).Replace("`r`n","`n")) {
  throw 'miniz license does not match the SDK'
}
if (!(Test-Path -LiteralPath '.deps/webview2/build/native/include/WebView2.h')) {
  Expand-Archive -LiteralPath .deps/webview2.zip -DestinationPath .deps/webview2 -Force
}
foreach ($file in 'LICENSE.txt','NOTICE.txt') {
  Copy-Item -LiteralPath ".deps/webview2/$file" -Destination "plugin/assets/webview2-$file" -Force
}
$gate=Get-Content -Encoding UTF8 -LiteralPath 'plugin/assets/gate-source.json' -Raw | ConvertFrom-Json
foreach($asset in $gate.output.psobject.Properties) {
  $dir=if($asset.Name -match '\.(h|ico)$'){'src'}elseif($asset.Name.EndsWith('.svg')){'plugin/assets'}else{'plugin/ui'}
  if((Get-FileHash -LiteralPath (Join-Path $dir $asset.Name)).Hash -ne $asset.Value) {
    throw "Gate snapshot changed. Refresh via tools/sync-gate.mjs before building."
  }
}
$testMode = if ($Checks) {'ON'} else {'OFF'}
$vsMajor = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion
$generator = if ($vsMajor.StartsWith('18.')) {'Visual Studio 18 2026'} else {'Visual Studio 17 2022'}
& $cmake -S . -B build -G $generator -A x64 "-DCUEFRAME_TESTS=$testMode"
if($LASTEXITCODE) {throw "CMake configuration failed"}
& $cmake --build build --config Release --parallel 4
if($LASTEXITCODE) {throw "Build failed"}
