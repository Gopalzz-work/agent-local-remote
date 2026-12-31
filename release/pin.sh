#!/usr/bin/env bash
# Puts the version and the hash of a release into the plugin. The plugin then accepts only this archive.
#   pin.sh <SHA256SUMS of the release> [<folder of the plugin>]
set -euo pipefail

(($# == 1 || $# == 2)) || { echo 'usage: pin.sh <SHA256SUMS> [<plugin folder>]' >&2; exit 2; }
plugin=${2:-${BASH_SOURCE[0]%/*}/../plugin}
line=$(grep -E '^[0-9a-f]{64}  alr-[0-9]+\.[0-9]+\.[0-9]+-windows-x64\.tar\.gz$' "$1") && [[ $line != *$'\n'* ]] ||
  { echo "error: $1 does not name one archive." >&2; exit 1; }
version=${line#*  alr-}
version=${version%-windows-x64.tar.gz}
printf '%s\n' "$line" >"$plugin/programs.sha256"
sed -i -E "s/(\"version\": )\"[^\"]*\"/\\1\"$version\"/" "$plugin/.claude-plugin/plugin.json"
echo "The plugin has the version $version."
