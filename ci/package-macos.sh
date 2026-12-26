#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

if [[ $# -ne 2 || $1 != *.app || $2 != *.zip ]]; then
    echo 'Usage: bash ci/package-macos.sh <staged-app.app> <output.zip>' >&2
    exit 2
fi
if [[ $(uname -s) != Darwin ]]; then
    echo 'Packaging a macOS app requires macOS and the Xcode command-line tools.' >&2
    exit 2
fi

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
app=$(cd "$(dirname "$1")" && pwd -P)/$(basename "$1")
mkdir -p "$(dirname "$2")"
output_dir=$(cd "$(dirname "$2")" && pwd -P)
archive=$output_dir/$(basename "$2")
brew_prefix=$(brew --prefix)
brew_cellar=$(brew --cellar)

cmake "-DEDLITE_APP=$app" "-DBREW_PREFIX=$brew_prefix" "-DBREW_CELLAR=$brew_cellar" \
    -P "$script_dir/bundle-macos.cmake"

# Fixing load paths invalidates existing signatures. Sign bundled code before
# signing the outer app so that the final bundle seals the embedded copies.
frameworks=$app/Contents/Frameworks
if [[ -d $frameworks ]]; then
    find "$frameworks" -type f -name '*.dylib' -exec codesign --force --sign - {} +
    find "$frameworks" -depth -type d -name '*.framework' -exec codesign --force --sign - {} +
fi
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"

scratch=$(mktemp -d "$output_dir/.edlite-package.XXXXXX")
trap 'rm -rf -- "$scratch"' EXIT
ditto -c -k --keepParent "$app" "$scratch/edlite.zip"
mv -f "$scratch/edlite.zip" "$archive"
