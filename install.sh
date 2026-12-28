#!/bin/sh
# Connects a PlayDeck running Playdeck AI to other coding assistants: codex, opencode, copilot,
# cursor (now Grok Build) and antigravity. Name the ones to connect, also when the PlayDeck
# already works with Claude Code or another assistant: each has its own hooks.
# (For Claude Code itself, install the plugin: see docs/playdeck-ai.md.)
#
#   curl -fsSL https://raw.githubusercontent.com/TG2025/Play_Deck/main/install.sh | sh -s -- codex
#
# Downloads the helper of the newest Playdeck AI release, checks its checksum and runs its
# setup, which copies it to ~/.claude/playdeck. Run it again to update.
# PLAYDECK_VERSION=1.1.0 picks a release. Arguments go to setup: [names] [address]
# [pairing code]. Without names, it asks about those it finds.
# macOS, Linux and Git Bash on Windows; install.ps1 is the same for PowerShell.
set -eu

releases=${PLAYDECK_RELEASES:-https://github.com/TG2025/Play_Deck/releases/download}
list=${PLAYDECK_RELEASE_LIST:-https://api.github.com/repos/TG2025/Play_Deck/releases?per_page=50}

fail() { echo "$1" >&2; exit 1; }

usable() {
  # macOS without the developer tools has a python3 that only opens an install dialog
  if [ "$(command -v "$1")" = /usr/bin/python3 ] && [ "$(uname)" = Darwin ]; then
    xcode-select -p >/dev/null 2>&1 || return 1
  fi
  "$1" -c 'import sys; sys.exit(sys.version_info < (3, 9))' >/dev/null 2>&1 </dev/null
}

get() { curl -fsSL --retry 2 -o "$2" "$1"; }

# In a function, so a download of this script that breaks off runs nothing
main() {
  command -v curl >/dev/null 2>&1 || fail "This needs curl. Install it and try again."
  py=
  for p in python3 python py; do
    if command -v "$p" >/dev/null 2>&1 && usable "$p"; then py=$p; break; fi
  done
  [ -n "$py" ] || fail "This needs Python 3.9 or newer (python.org, or your package manager). Install it and try again."

  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  trap 'exit 1' HUP INT TERM

  version=${PLAYDECK_VERSION:-}
  if [ -z "$version" ]; then
    get "$list" "$tmp/list.json" || fail "Can't reach GitHub to find the newest release."
    version=$("$py" -I -c '
import json, sys
for r in json.load(open(sys.argv[1], encoding="utf-8")):
    if r["tag_name"].startswith("playdeck-ai-v") and not r["prerelease"] and not r["draft"]:
        sys.stdout.write(r["tag_name"][13:])
        break' "$tmp/list.json")
    [ -n "$version" ] || fail "There is no Playdeck AI release yet: https://github.com/TG2025/Play_Deck/releases"
  fi

  file=playdeck-helper-$version.zip
  echo "Downloading the PlayDeck helper $version..."
  get "$releases/playdeck-ai-v$version/$file" "$tmp/$file" &&
    get "$releases/playdeck-ai-v$version/SHA256SUMS.txt" "$tmp/SHA256SUMS.txt" ||
    fail "Release $version has no helper to download. It needs Playdeck AI 1.1.0 or newer."
  "$py" -I -c '
import hashlib, os, sys, zipfile
folder, name = sys.argv[1:]
path = os.path.join(folder, name)
with open(path, "rb") as f:
    got = hashlib.sha256(f.read()).hexdigest()
with open(os.path.join(folder, "SHA256SUMS.txt"), encoding="utf-8") as f:
    wanted = [line.split()[0] for line in f if line.split()[1:] == [name]]
if wanted != [got]:
    sys.exit("The download does not match its checksum, so nothing was installed. Try again.")
zipfile.ZipFile(path).extractall(os.path.join(folder, "helper"))' "$tmp" "$file" || exit 1

  # Piped into sh, stdin is this script: let setup ask its questions in the terminal
  if [ ! -t 0 ] && [ -t 1 ] && (: </dev/tty) 2>/dev/null; then
    "$py" "$tmp/helper/playdeck.py" setup "$@" </dev/tty
  else
    "$py" "$tmp/helper/playdeck.py" setup "$@"
  fi
  echo
  echo "To see or change what is connected: sh ~/.claude/playdeck/helper/run.sh agents (or connect, disconnect, setup)"
}

main "$@"
