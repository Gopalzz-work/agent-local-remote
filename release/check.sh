#!/usr/bin/env bash
# Uses the archive of a release as a person does: the plugin gets it, checks it and starts it. Only in Git Bash.
#   check.sh <folder with the archive and SHA256SUMS>
set -euo pipefail

(($# == 1)) || { echo 'usage: check.sh <folder>' >&2; exit 2; }
repo=$(cd "${BASH_SOURCE[0]%/*}/.." && pwd)
packed=$(cd "$1" && pwd -W)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cp -R "$repo/plugin" "$work/plugin"
bash "$repo/release/pin.sh" "$packed/SHA256SUMS" "$work/plugin"
LOCALAPPDATA=$(cd "$work" && pwd -W)
export LOCALAPPDATA ALR_DOWNLOAD_URL="file:///$packed" ALR_STATE_DIR="$LOCALAPPDATA/state"
unset ALR_PROGRAMS_DIR

version=$(sed -nE 's/.*"version": "([^"]*)".*/\1/p' "$work/plugin/.claude-plugin/plugin.json")
[[ $("$work/plugin/bin/alr" --version | tr -d '\r') == "alr $version" ]] || { echo 'error: wrong version' >&2; exit 1; }
folder=$("$work/plugin/bin/alr" --folder)
(cd "$folder" && sha256sum --check --quiet SHA256SUMS)
[[ $("$folder/kit/windows-x64/alr-target.exe" --version | tr -d '\r') == "alr-target $version" ]] ||
  { echo 'error: The Target Tool has another version.' >&2; exit 1; }
# A missing file of the Setup Kit gives a note on stderr.
notes=$("$work/plugin/bin/alr" kit "$LOCALAPPDATA/kit" 2>&1 >/dev/null)
[[ -z $notes ]] || { echo "error: $notes" >&2; exit 1; }
echo "The release $version works."
