#!/usr/bin/env bash
# Builds the test programs of the packages that images use, as ok images for both processors:
# tools/ci/images.sh <out> gives <out>/<processor>/<program>.oke.
set -euo pipefail
out="${1:?usage: images.sh <out>}"
packages=(xbus hostdoor-host)
for arch in x86_64 aarch64; do
  mkdir -p "$out/$arch"
  for package in "${packages[@]}"; do mcpp test --no-run -p "$package" --target "$arch-openkal"; done
  find "target/$arch-openkal" -path '*/bin/*_test.oke' -exec cp {} "$out/$arch/" \;
  ls -l "$out/$arch"
done
