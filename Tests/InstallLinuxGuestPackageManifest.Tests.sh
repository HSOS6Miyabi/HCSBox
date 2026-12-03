#!/bin/sh
# Execute only the production installer manifest loop; never run installer actions.
# Usage: InstallLinuxGuestPackageManifest.Tests.sh PACKAGE_DIRECTORY SHA256SUMS_PATH [INSTALLER_SCRIPT]
set -eu

if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "Usage: $0 PACKAGE_DIRECTORY SHA256SUMS_PATH [INSTALLER_SCRIPT]" >&2
    exit 2
fi

package_arg=$1
manifest_arg=$2
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
if [ "$#" -eq 3 ]; then installer=$3; else installer=$script_dir/../GuestTool/InstallLinuxGuestPackage.sh; fi
[ -d "$package_arg" ] || { echo 'Package directory is required.' >&2; exit 2; }
[ -f "$manifest_arg" ] && [ ! -L "$manifest_arg" ] || { echo 'A regular manifest file is required.' >&2; exit 2; }
[ -f "$installer" ] && [ ! -L "$installer" ] || { echo 'A regular installer script is required.' >&2; exit 2; }

package=$(CDPATH= cd -- "$package_arg" && pwd -P)
manifest_parent=$(CDPATH= cd -- "$(dirname -- "$manifest_arg")" && pwd -P)
manifest=$manifest_parent/$(basename -- "$manifest_arg")
installer=$(CDPATH= cd -- "$(dirname -- "$installer")" && pwd -P)/$(basename -- "$installer")
[ "$manifest" = "$package/SHA256SUMS" ] || {
    echo 'Manifest must be the package directory SHA256SUMS file.' >&2
    exit 2
}

tmp_parent=$(printenv TMPDIR 2>/dev/null || printf '/tmp')
tmp_parent=$(CDPATH= cd -- "$tmp_parent" && pwd -P)
tmp_root=$(mktemp -d "$tmp_parent/.nanabox-package-manifest.XXXXXXXX")
tmp_name=$(basename -- "$tmp_root")
printf '%s\n' "$tmp_name" > "$tmp_root/.fixture-marker"
chmod 0600 "$tmp_root/.fixture-marker"

cleanup() {
    result=$?
    trap - EXIT HUP INT TERM
    case "$tmp_root" in "$tmp_parent"/.nanabox-package-manifest.*) ;; *)
        echo "Refusing cleanup outside the isolated manifest fixture: $tmp_root" >&2
        exit 1
        ;;
    esac
    if [ ! -d "$tmp_root" ] || [ -L "$tmp_root" ] ||
       [ "$(stat -c %u "$tmp_root")" != "$(id -u)" ] ||
       [ "$(stat -c %a "$tmp_root")" != 700 ] ||
       [ ! -f "$tmp_root/.fixture-marker" ] || [ -L "$tmp_root/.fixture-marker" ] ||
       [ "$(cat "$tmp_root/.fixture-marker")" != "$tmp_name" ]; then
        echo "Refusing cleanup because fixture ownership/identity changed: $tmp_root" >&2
        exit 1
    fi
    rm -rf -- "$tmp_root"
    exit "$result"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

loop=$tmp_root/manifest-loop.sh
awk -v end='(cd "$package" && sha256sum -c SHA256SUMS >/dev/null)' '
    $0 == "# Validate every manifest name before allowing sha256sum to open it." { copying = 1 }
    copying { print }
    copying && $0 == end { found = 1; exit }
    END { if (!found) exit 1 }
' "$installer" > "$loop" || {
    echo 'Could not extract the production installer manifest loop.' >&2
    exit 1
}
[ -s "$loop" ] || { echo 'Extracted production manifest loop is empty.' >&2; exit 1; }
sh -n "$loop"

run_loop() {
    sh -eu -c '
        package=$1
        loop=$2
        regular() {
            [ -f "$1" ] && [ ! -L "$1" ] && [ "$(stat -c %h "$1")" = 1 ] || {
                echo "Mock regular check rejected: $1" >&2
                exit 1
            }
        }
        . "$loop"
    ' sh "$1" "$loop"
}

entry_count=$(awk 'NF { count++ } END { print count + 0 }' "$manifest")
[ "$entry_count" -gt 0 ] || { echo 'Package manifest is empty.' >&2; exit 1; }
run_loop "$package"
printf 'ok - production installer loop accepted %s manifest entries\n' "$entry_count"

# Exercise failures on a private package copy so the supplied CI package is never changed.
test_package=$tmp_root/package
mkdir "$test_package"
cp -R "$package/." "$test_package/"
test_manifest=$test_package/SHA256SUMS
cp "$test_manifest" "$tmp_root/original-SHA256SUMS"

printf 'unexpected test payload\n' > "$test_package/unexpected.bin"
unknown_digest=$(sha256sum "$test_package/unexpected.bin" | awk '{ print $1 }')
printf '%s  unexpected.bin\n' "$unknown_digest" >> "$test_manifest"
if run_loop "$test_package" > "$tmp_root/unknown.log" 2>&1; then
    echo 'Unknown manifest entry was accepted.' >&2
    exit 1
fi
grep -Fq 'The package contains an unexpected manifest entry.' "$tmp_root/unknown.log" || {
    cat "$tmp_root/unknown.log" >&2
    echo 'Unknown entry failed for an unexpected reason.' >&2
    exit 1
}
printf 'ok - production installer loop rejected an unknown manifest entry\n'

cp "$tmp_root/original-SHA256SUMS" "$test_manifest"
printf '%064d  ../outside\n' 0 >> "$test_manifest"
if run_loop "$test_package" > "$tmp_root/traversal.log" 2>&1; then
    echo 'Parent traversal manifest entry was accepted.' >&2
    exit 1
fi
grep -Fq 'Invalid package path.' "$tmp_root/traversal.log" || {
    cat "$tmp_root/traversal.log" >&2
    echo 'Traversal entry failed for an unexpected reason.' >&2
    exit 1
}
printf 'ok - production installer loop rejected a ../ manifest path\n'
