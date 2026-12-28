# Finds Python 3.9+ and runs playdeck.py with it: Windows without Git Bash.
# Same rules as run.sh. Works with Windows PowerShell 5.1. ASCII only.
$script = Join-Path $PSScriptRoot 'playdeck.py'
$candidates = @()

# The Python that ran /playdeck:setup; it is often not on PATH
$base = $env:USERPROFILE
if (-not $base) { $base = $HOME }
$savedFile = Join-Path $base '.claude/playdeck/python'
if (Test-Path -LiteralPath $savedFile) {
  $saved = Get-Content -LiteralPath $savedFile -TotalCount 1 -Encoding UTF8
  if ($saved -and (Test-Path -LiteralPath $saved)) {
    & $saved $script @args
    exit $LASTEXITCODE
  }
}

foreach ($name in 'py', 'python', 'python3') {
  if (-not (Get-Command $name -CommandType Application -ErrorAction SilentlyContinue)) { continue }
  # The Microsoft Store's placeholder python.exe fails this check. The empty pipe keeps
  # the check from reading the hook's input.
  $null | & $name -c 'import sys; sys.exit(sys.version_info < (3, 9))' 2>&1 | Out-Null
  if ($LASTEXITCODE -eq 0) {
    & $name $script @args
    exit $LASTEXITCODE
  }
}

if ('hook', 'wait', 'statusline', 'listen', 'bridge' -contains $args[0]) { exit 0 }
Write-Output 'The PlayDeck plugin needs Python 3.9 or newer, and none was found.'
exit 127
