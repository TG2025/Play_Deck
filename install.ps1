# Connects a PlayDeck running Playdeck AI to other coding assistants: codex, opencode, copilot,
# cursor (now Grok Build) and antigravity. Name the ones to connect, also when the PlayDeck
# already works with Claude Code or another assistant: each has its own hooks.
# (For Claude Code itself, install the plugin: see docs/playdeck-ai.md.)
#
#   & ([scriptblock]::Create((irm https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.ps1))) codex
#
# Downloads the helper of the newest Playdeck AI release, checks its checksum and runs its
# setup, which copies it to .claude\playdeck in your user folder. Run it again to update.
# $env:PLAYDECK_VERSION = '1.1.0' picks a release. Same rules as install.sh.
# Works with Windows PowerShell 5.1. ASCII only.

function Install-PlayDeckHelper {
  $ErrorActionPreference = 'Stop'
  $ProgressPreference = 'SilentlyContinue'  # the progress bar makes downloads very slow in 5.1
  [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
  $releases = $env:PLAYDECK_RELEASES
  if (-not $releases) { $releases = 'https://github.com/TG2025/Play_Deck/releases/download' }
  $list = $env:PLAYDECK_RELEASE_LIST
  if (-not $list) { $list = 'https://api.github.com/repos/TG2025/Play_Deck/releases?per_page=50' }

  $py = $null
  foreach ($name in 'py', 'python', 'python3') {
    if (-not (Get-Command $name -CommandType Application -ErrorAction SilentlyContinue)) { continue }
    # The Microsoft Store's placeholder python.exe fails this check. It may write to stderr,
    # which Windows PowerShell would treat as an error here.
    $ErrorActionPreference = 'Continue'
    $null | & $name -c 'import sys; sys.exit(sys.version_info < (3, 9))' 2>&1 | Out-Null
    $ok = $LASTEXITCODE -eq 0
    $ErrorActionPreference = 'Stop'
    if ($ok) { $py = $name; break }
  }
  if (-not $py) { throw 'This needs Python 3.9 or newer, from python.org. Install it and try again.' }

  $version = $env:PLAYDECK_VERSION
  if (-not $version) {
    $found = Invoke-RestMethod -UseBasicParsing $list
    $newest = $found | Where-Object { $_.tag_name -like 'playdeck-ai-v*' -and -not $_.prerelease -and -not $_.draft } |
      Select-Object -First 1
    if (-not $newest) { throw 'There is no Playdeck AI release yet: https://github.com/TG2025/Play_Deck/releases' }
    $version = $newest.tag_name.Substring(13)
  }

  $tmp = Join-Path ([IO.Path]::GetTempPath()) ('playdeck-' + [Guid]::NewGuid().ToString('N'))
  New-Item -ItemType Directory $tmp | Out-Null
  try {
    $file = "playdeck-helper-$version.zip"
    $zip = Join-Path $tmp $file
    $sums = Join-Path $tmp 'SHA256SUMS.txt'
    Write-Host "Downloading the PlayDeck helper $version..."
    try {
      Invoke-WebRequest -UseBasicParsing "$releases/playdeck-ai-v$version/$file" -OutFile $zip
      Invoke-WebRequest -UseBasicParsing "$releases/playdeck-ai-v$version/SHA256SUMS.txt" -OutFile $sums
    } catch {
      throw "Can't download the helper of release $version (it needs Playdeck AI 1.1.0 or newer). $($_.Exception.Message)"
    }
    # .NET instead of Get-FileHash and Expand-Archive: Windows PowerShell doesn't find those
    # when it was started from PowerShell 7
    $sha = [Security.Cryptography.SHA256]::Create()
    $got = [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($zip))) -replace '-', ''
    $wanted = Get-Content -LiteralPath $sums | Where-Object { ($_ -split '\s+')[1] -eq $file } |
      ForEach-Object { ($_ -split '\s+')[0] }
    if (-not $wanted -or $wanted -ne $got) {
      throw 'The download does not match its checksum, so nothing was installed. Try again.'
    }
    $helper = Join-Path $tmp 'helper'
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $helper)
    $ErrorActionPreference = 'Continue'
    & $py (Join-Path $helper 'playdeck.py') setup @args
    $global:LASTEXITCODE = $LASTEXITCODE
    if ($LASTEXITCODE -ne 0) { return }
    Write-Host ''
    Write-Host 'To see or change what is connected (agents, connect, disconnect, setup):'
    Write-Host '  powershell -ExecutionPolicy Bypass -File "$HOME\.claude\playdeck\helper\run.ps1" agents'
  } finally {
    Remove-Item -Recurse -Force -LiteralPath $tmp
  }
}

try {
  Install-PlayDeckHelper @args
  $code = $LASTEXITCODE
} catch {
  Write-Host $_.Exception.Message -ForegroundColor Red
  $code = 1
}
if ($PSCommandPath) { exit $code }  # run from a file; with iex, exit would close the window
