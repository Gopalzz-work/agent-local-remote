#!/usr/bin/env bash
# Makes the archive of a release and the file SHA256SUMS.
#   pack.sh <version> <folder with the Windows programs> <linux-x64/alr-target> <linux-arm64/alr-target> <new folder>
# The folder with the Windows programs is the "bin" folder of the build. It also has script, kit and licenses.
set -euo pipefail

(($# == 5)) || { echo 'usage: pack.sh <version> <windows folder> <x64 alr-target> <arm64 alr-target> <new folder>' >&2; exit 2; }
version=$1 windows=$2 x64=$3 arm64=$4 out=$5
name=alr-$version
mkdir -p "$out"
stage=$(mktemp -d "$out/stage-XXXXXX")
trap 'rm -rf "$stage"' EXIT
top=$stage/$name

mkdir -p "$top/kit/windows-x64" "$top/kit/linux-x64" "$top/kit/linux-arm64"
cp "$windows/alr.exe" "$windows/alr-broker.exe" "$top/"
cp -R "$windows/script" "$windows/licenses" "$top/"
cp "$windows/kit/setup.ps1" "$windows/kit/setup.sh" "$top/kit/"
cp "$windows/alr-target.exe" "$top/kit/windows-x64/"
cp "$x64" "$top/kit/linux-x64/alr-target"
cp "$arm64" "$top/kit/linux-arm64/alr-target"
for license in OpenSSL LZ4 musl GPL-3.0 LGPL-3.0; do
  [[ -s $top/licenses/$license.txt ]] || { echo "error: The license $license.txt is missing." >&2; exit 1; }
done

# A test build can take a password from a program in the place of a person.
if grep -rlq ALR_TEST_PASSWORD_INPUT "$top"; then
  echo 'error: These programs are a test build. Use the presets windows-release and linux-release.' >&2
  exit 1
fi

find "$top" -type f -exec chmod 644 {} +
chmod 755 "$top/kit/setup.sh" "$top"/kit/linux-*/alr-target
(cd "$top" && find . -type f ! -name SHA256SUMS -printf '%P\0' | sort -z | xargs -0 sha256sum --text >SHA256SUMS)
archive=$name-windows-x64.tar.gz
tar -C "$stage" --sort=name --owner=0 --group=0 --numeric-owner -czf - "$name" >"$out/$archive"
(cd "$out" && sha256sum --text "$archive" >SHA256SUMS)
echo "$out/$archive"
