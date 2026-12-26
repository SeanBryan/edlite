#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

[[ $# == 2 || $# == 3 ]] || fail 'Usage: bash ci/package-windows.sh path/to/edlite.exe path/to/new-portable-folder [matching-source.zip]'
[[ ${MSYSTEM:-} == UCRT64 && -n ${MINGW_PREFIX:-} ]] || fail 'Run this from an MSYS2 UCRT64 shell.'

executable=$1
destination=${2%/}
source_archive=${3:-}
project_dir=$(cd "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
prefix=${MINGW_PREFIX%/}
toolchain_bin=$prefix/bin
objdump=$toolchain_bin/objdump.exe
windows_dir=${SYSTEMROOT:-${SystemRoot:-}}
[[ -n $windows_dir ]] || fail 'The Windows system directory could not be identified.'
system32=$(cygpath -u "$windows_dir")/System32
[[ -d $system32 ]] || fail "Windows System32 directory $system32 does not exist."
[[ -f $executable ]] || fail "edlite executable $executable does not exist."
[[ -z $source_archive || -f $source_archive ]] || fail "Source archive $source_archive does not exist."
[[ -x $objdump ]] || fail "UCRT64 objdump does not exist at $objdump."
[[ -n $destination && ! -e $destination && ! -L $destination ]] || fail "The output folder $destination must be new."

parent=$(dirname -- "$destination")
mkdir -p -- "$parent"
stage=$(mktemp -d "$parent/.edlite-portable.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
cp -- "$executable" "$stage/edlite.exe"
cp -- "$project_dir/LICENSE" "$project_dir/NOTICE.md" "$project_dir/packaging/icons/ICON-LICENSE.md" "$stage/"
if [[ -n $source_archive ]]; then
    cp -- "$source_archive" "$stage/edlite-source.zip"
fi

notice=$stage/THIRD-PARTY.txt
cat > "$notice" <<'EOF'
Windows build dependencies in edlite

The DLLs and the compiled-in nlohmann/json headers come from MSYS2 UCRT64
packages. The package pages link to source recipes and available source
archives. License files are copied to licenses/ when present.

EOF

declare -A seen=() package_versions=()
queue=("$stage/edlite.exe")
license_prefix=$prefix/share/licenses/

record_package() {
    local library=$1 package files path relative
    package=$(pacman -Qqo -- "$library") || fail "Cannot identify the MSYS2 package for $library"
    if [[ ! ${package_versions[$package]+recorded} ]]; then
        package_versions[$package]=$(pacman -Q -- "$package")
        files=$(pacman -Qlq -- "$package")
        while IFS= read -r path; do
            [[ $path == "$license_prefix"* && -f $path ]] || continue
            relative=${path#"$license_prefix"}
            mkdir -p -- "$(dirname -- "$stage/licenses/$relative")"
            cp -- "$path" "$stage/licenses/$relative"
        done <<< "$files"
    fi
    printf '%s\t%s\thttps://packages.msys2.org/package/%s\n' \
        "${library##*/}" "${package_versions[$package]}" "$package" >> "$notice"
}

json_header=$prefix/include/nlohmann/json.hpp
if [[ -f $json_header ]]; then
    record_package "$json_header"
fi

for ((index = 0; index < ${#queue[@]}; ++index)); do
    binary=${queue[index]}
    if ! imports=$(LC_ALL=C "$objdump" -p -- "$binary" | awk '
        /file format pei-x86-64[[:space:]]*$/ { is_pe = 1 }
        /^[[:space:]]*DLL Name:[[:space:]]+/ {
            sub(/^[[:space:]]*DLL Name:[[:space:]]+/, "")
            sub(/[[:space:]]+$/, "")
            print
        }
        END { if (!is_pe) exit 1 }
    '); then
        fail "Could not inspect $binary as a 64-bit Windows executable or DLL."
    fi
    while IFS= read -r dll; do
        [[ -n $dll ]] || continue
        key=${dll,,}
        [[ $key =~ ^[a-z0-9_.+-]+\.(dll|drv)$ ]] || fail "Unexpected import name $dll in $binary."
        [[ ! ${seen[$key]+visited} ]] || continue
        seen[$key]=1

        # API-set imports are resolved by the Windows loader.
        case $key in
            api-ms-win-*.dll|ext-ms-win-*.dll) continue ;;
            msys-2.0.dll|cygwin1.dll) fail "Unexpected POSIX runtime dependency $dll." ;;
            # Windows provides .drv imports such as WINSPOOL.DRV.
            *.drv)
                [[ -f $system32/$dll ]] || fail "Missing Windows system module $dll imported by ${binary##*/}"
                continue
                ;;
        esac

        library=$toolchain_bin/$dll
        if [[ -f $library ]]; then
            cp -- "$library" "$stage/$dll"
            record_package "$library"
            queue+=("$stage/$dll")
        elif [[ ! -f $system32/$dll ]]; then
            fail "Missing DLL $dll imported by ${binary##*/}"
        fi
    done <<< "$imports"
done

mv -Tn -- "$stage" "$destination"
[[ ! -e $stage ]] || fail "The output folder $destination was created during packaging."
trap - EXIT
printf 'Packaged %s alongside %d runtime DLLs.\n' "$destination/edlite.exe" "$((${#queue[@]} - 1))"
