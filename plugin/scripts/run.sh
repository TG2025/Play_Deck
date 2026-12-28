#!/bin/sh
# Finds Python 3.9+ and runs playdeck.py with it: macOS, Linux and Git Bash on Windows.
# run.ps1 is the same for PowerShell. Hooks must never fail because Python is missing,
# so for them that is a silent exit 0; the commands a person runs say what to install.
dir=$(dirname "$0")
home=${USERPROFILE:-$HOME}

usable() {
  # macOS without the developer tools has a python3 that only opens an install dialog
  if [ "$(command -v "$1")" = /usr/bin/python3 ] && [ "$(uname)" = Darwin ]; then
    xcode-select -p >/dev/null 2>&1 || return 1
  fi
  "$1" -c 'import sys; sys.exit(sys.version_info < (3, 9))' >/dev/null 2>&1 </dev/null
}

# The Python that ran /playdeck:setup, saved on Windows where it is often not on PATH
saved=
[ -f "$home/.claude/playdeck/python" ] && IFS= read -r saved < "$home/.claude/playdeck/python"
[ -n "$saved" ] && [ -x "$saved" ] && exec "$saved" "$dir/playdeck.py" "$@"

for py in python3 python py; do
  command -v "$py" >/dev/null 2>&1 && usable "$py" && exec "$py" "$dir/playdeck.py" "$@"
done

case "$1" in
  hook|wait|statusline|listen|bridge) exit 0 ;;
esac
echo "The PlayDeck plugin needs Python 3.9 or newer, and none was found." >&2
exit 127
