[CmdletBinding()]
param([switch]$NoShortcut)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$plugin = Join-Path $root 'plugin'
$manifest = Get-Content -LiteralPath (Join-Path $plugin 'plugin.json') -Encoding UTF8 -Raw | ConvertFrom-Json
$exe = Join-Path $plugin 'bin\CueFrame.exe'
if ((Get-Item -LiteralPath $exe).VersionInfo.ProductVersion -ne $manifest.version) {
  throw "Rebuild CueFrame before installing the plugin."
}
$cli = (Get-Command codex.exe -ErrorAction Stop).Source
$sources = & $cli plugin marketplace list
if ($LASTEXITCODE) { throw 'Cannot list Codex marketplaces.' }
$match = @($sources | Where-Object { $_ -match '^cueframe-local\s+' })
if ($match.Count) {
  $source = ($match[0] -replace '^cueframe-local\s+', '').Trim()
  if ([IO.Path]::GetFullPath($source) -ne [IO.Path]::GetFullPath($root)) {
    throw "Another CueFrame source is already registered at $source. Install from that directory instead."
  }
} else {
  & $cli plugin marketplace add $root --json
  if ($LASTEXITCODE) { throw 'Cannot register this marketplace.' }
}
function Test-CueFrameInstall($Destination) {
  $files=@('plugin.json','mcp.json','ui\app.js','ui\view.js','ui\style.css','ui\Index.html','ui\gate.js','ui\gate.css',
           'assets\gate-source.json','assets\miniz-license.txt','bin\CueFrame.exe','assets\icon.svg','skills\cueframe\SKILL.md')
  if(Test-Path -LiteralPath (Join-Path $plugin 'ui\fonts\index.css')) {
    $files+=@(Get-ChildItem -LiteralPath (Join-Path $plugin 'ui\fonts') -File | ForEach-Object { 'ui\fonts\'+$_.Name })
  }
  foreach ($file in $files) {
    $path=Join-Path $Destination $file
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
    if ((Get-FileHash -LiteralPath $path).Hash -ne (Get-FileHash -LiteralPath (Join-Path $plugin $file)).Hash) {return $false}
  }
  return $true
}
$base = if ($env:CODEX_HOME) {$env:CODEX_HOME} else {Join-Path $HOME '.codex'}
$dest = Join-Path $base ("plugins\cache\cueframe-local\cueframe\"+$manifest.version)
$installed = (& $cli plugin list -m cueframe-local --json | ConvertFrom-Json).installed |
  Where-Object { $_.enabled -and $_.version -eq $manifest.version }
if (!$installed -or !(Test-CueFrameInstall $dest)) {
  $added = & $cli plugin add cueframe@cueframe-local --json
  if (!$LASTEXITCODE) { $dest = ($added | ConvertFrom-Json).installedPath }
}
$confirmed = (& $cli plugin list -m cueframe-local --json | ConvertFrom-Json).installed |
  Where-Object { $_.enabled -and $_.version -eq $manifest.version }
if (!$confirmed -or !(Test-CueFrameInstall $dest)) {
  throw 'Cannot verify the installed plugin. Close old CueFrame windows and try again.'
}
$bin=Join-Path $dest 'bin\CueFrame.exe'
if (!$NoShortcut) {
  $programs=[Environment]::GetFolderPath([Environment+SpecialFolder]::Programs)
  $name='CueFrame'
  $shortcut=Join-Path $programs ($name+'.lnk')
  $shell=New-Object -ComObject WScript.Shell
  $entry=$shell.CreateShortcut($shortcut)
  if((Test-Path -LiteralPath $shortcut) -and ($entry.TargetPath -notlike "*\cueframe-local\cueframe\*\bin\CueFrame.exe")){
    $desktop = Join-Path $env:LOCALAPPDATA 'Programs\CueFrame'
    $folder = '(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}(\.[1-9][0-9]{0,4})?'
    if ($entry.TargetPath -match ('^'+[regex]::Escape($desktop)+'\\(?<version>'+$folder+')\\plugin\\bin\\CueFrame\.exe\z') -and
        !($Matches.version.Split('.') | Where-Object { [int]$_ -gt 65535 })) {
      Write-Output "CueFrame $($manifest.version) plugin is ready. Kept the desktop shortcut."
      return
    }
    throw 'The shortcut name is in use.'
  }
  $entry.TargetPath=$bin
  $entry.WorkingDirectory=$dest
  $entry.IconLocation="$bin,0"
  $entry.Description=$name
  $entry.Save()
  if($shell.CreateShortcut($shortcut).TargetPath -ne $bin){throw 'Cannot verify the shortcut.'}
  # Retire only an unmodified link created by the previous installer.
  $legacy=([string][char]0x968F)+[char]0x8BB2+' '+[char]0xB7+' CueFrame'
  $oldLink=Join-Path $programs ($legacy+'.lnk')
  if(Test-Path -LiteralPath $oldLink -PathType Leaf) {
    $oldEntry=$shell.CreateShortcut($oldLink)
    $cacheRoot=Join-Path $base 'plugins\cache\cueframe-local\cueframe'
    $expected='^'+[regex]::Escape($cacheRoot)+'\\[0-9]+\.[0-9]+\.[0-9]+\\bin\\CueFrame\.exe$'
    if($oldEntry.TargetPath -match $expected -and !$oldEntry.Arguments -and $oldEntry.Description -eq $legacy) {
      Remove-Item -LiteralPath $oldLink
    }
  }
}
Write-Output "CueFrame $($manifest.version) is ready at $bin"
