# The VST 2 add-on for HO[LO] Engine (holo-vst2), for you alone (no administrator). In PowerShell:
#
#   irm https://github.com/shooter-git/holo-vst2/releases/latest/download/install.ps1 | iex
#
# It reads what the latest release offers (holo-addon.json), downloads the add-on for this computer,
# checked against its sha256, and puts it in HO[LO] Engine's add-ons folder (%APPDATA%\HOLO Engine\addons\
# vst2). Start HO[LO] Engine again and it finds it; with HO[LO] Engine 0.24.0 or later it keeps the add-on
# up to date from then on. Run it again to repair it.
#
# Settings, for testing: HOLO_ENGINE_ADDONS (HO[LO] Engine's add-ons folder: the first it names), and
# HOLO_VST2_RELEASE_BASE (another release's folder). Plain ASCII, and no `exit`: it runs in your window.
& {
  $ErrorActionPreference = 'Stop'
  $ProgressPreference = 'SilentlyContinue'
  [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

  $arch = $env:PROCESSOR_ARCHITEW6432
  if (-not $arch) { $arch = $env:PROCESSOR_ARCHITECTURE }
  $platform = switch ($arch) { 'AMD64' { 'win32-x64' } default { $null } }
  $addons = if ($env:HOLO_ENGINE_ADDONS) { ($env:HOLO_ENGINE_ADDONS -split ';')[0] } else { Join-Path $env:APPDATA 'HOLO Engine\addons' }
  $base = if ($env:HOLO_VST2_RELEASE_BASE) { $env:HOLO_VST2_RELEASE_BASE } else { 'https://github.com/shooter-git/holo-vst2/releases/latest/download/' }
  if (-not $base.EndsWith('/')) { $base += '/' }
  $curl = Join-Path $env:SystemRoot 'System32\curl.exe'

  # https only, except from this computer itself (a release served from a folder here)
  function Test-Allowed([string]$url) {
    $uri = [Uri]$url
    ($uri.Scheme -eq 'https') -or ($uri.Scheme -eq 'http' -and @('127.0.0.1', 'localhost', '[::1]') -contains $uri.Host)
  }
  # downloaded whole (never sent on to plain http), and kept only when its sha256 is the release's
  function Get-Checked([string]$url, [string]$out, [string]$sha256) {
    if (-not (Test-Allowed $url)) { throw "a download isn't on https: $url" }
    & $curl -fsSL --proto-redir =https --retry 3 --retry-delay 2 -o $out $url
    if ($LASTEXITCODE -ne 0) { throw "couldn't download $url" }
    if ($sha256 -ne 'none') {
      if ($sha256 -notmatch '^[0-9a-fA-F]{64}$') { throw "the release doesn't say what $url should be" }
      if ((Get-FileHash -LiteralPath $out -Algorithm SHA256).Hash -ne $sha256.ToUpper()) {
        Remove-Item -LiteralPath $out -Force
        throw "$url isn't what the release says it is (its checksum doesn't match)"
      }
    }
  }

  try {
    if (-not $platform) { throw "this add-on is for 64-bit Intel/AMD Windows (this computer is $arch)" }
    if (-not (Test-Path -LiteralPath $curl)) { throw 'it needs Windows 10 (version 1803) or later' }
    Write-Host 'Installing the VST 2 add-on for HO[LO] Engine, for you alone (no administrator needed)'
    $tmp = Join-Path $env:TEMP ('holo-vst2-install-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Force -Path $tmp | Out-Null
    $dir = Join-Path $addons 'vst2'
    # (folders starting with a dot are never add-ons: HO[LO] Engine passes them by meanwhile)
    $staged = Join-Path $addons '.vst2.install'
    $old = Join-Path $addons '.vst2.old'
    try {
      Get-Checked ($base + 'holo-addon.json') (Join-Path $tmp 'holo-addon.json') 'none'
      $release = Get-Content -Raw -LiteralPath (Join-Path $tmp 'holo-addon.json') | ConvertFrom-Json
      if ($release.format -ne 'holo-addon' -or $release.id -ne 'vst2' -or $release.version -notmatch '^[0-9A-Za-z][0-9A-Za-z.+_-]{0,39}$') {
        throw "the release's description isn't one this installer can read"
      }
      $file = $release.files.$platform
      if (-not $file) { throw "holo-vst2 $($release.version) has nothing for this computer ($platform)" }
      $url = if ($file.url -match '^https?://') { $file.url } else { $base + $file.url }
      Write-Host "  holo-vst2 $($release.version)"
      Get-Checked $url (Join-Path $tmp 'holo-vst2.zip') $file.sha256

      New-Item -ItemType Directory -Force -Path $addons | Out-Null
      if (Test-Path -LiteralPath $staged) { Remove-Item -LiteralPath $staged -Recurse -Force }
      Expand-Archive -LiteralPath (Join-Path $tmp 'holo-vst2.zip') -DestinationPath $staged
      $module = Get-Content -Raw -LiteralPath (Join-Path $staged 'module.json') | ConvertFrom-Json
      if ($module.format -ne 'vst2' -or -not (Test-Path -LiteralPath (Join-Path $staged $module.exe))) {
        throw "holo-vst2 $($release.version)'s zip isn't the add-on"
      }
      # in place whole: the one there moved aside first (refused while HO[LO] Engine is using it)
      if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Recurse -Force }
      if (Test-Path -LiteralPath $dir) {
        try { Move-Item -LiteralPath $dir -Destination $old }
        catch { throw 'HO[LO] Engine is using the add-on there: quit HO[LO] Engine, then run this again' }
      }
      Move-Item -LiteralPath $staged -Destination $dir
      if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Recurse -Force -ErrorAction SilentlyContinue }
    } finally {
      if (Test-Path -LiteralPath $staged) { Remove-Item -LiteralPath $staged -Recurse -Force -ErrorAction SilentlyContinue }
      Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
    }
    Write-Host "The VST 2 add-on is in $dir."
    Write-Host 'Start HO[LO] Engine again: its log says "Plugin format module: VST2", and your VST 2 plugins are in the'
    Write-Host "studio's lists after its next look (Settings > Plugins: Look for new ones)."
    $global:LASTEXITCODE = 0
  } catch {
    Write-Host ''
    Write-Host "The VST 2 add-on wasn't installed: $($_.Exception.Message)" -ForegroundColor Red
    $global:LASTEXITCODE = 1
  }
}
