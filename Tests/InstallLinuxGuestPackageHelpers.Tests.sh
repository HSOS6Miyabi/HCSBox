#!/bin/sh
# Extract only the production path helpers and exercise them under an isolated
# root-owned fixture. The installer main body, services, and guest/VM are never run.
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)
installer=$repo_dir/GuestTool/InstallLinuxGuestPackage.sh

if [ "$(id -u)" -ne 0 ]; then
    echo 'SKIP: InstallLinuxGuestPackage helper fixture requires root-owned paths (run with sudo or as root).' >&2
    exit 77
fi

fixture_root=$(mktemp -d /root/.nanabox-install-linux-helpers.XXXXXXXX)
fixture_name=${fixture_root##*/}
chmod 0700 "$fixture_root"
printf '%s\n' "$fixture_name" > "$fixture_root/.fixture-marker"
chmod 0600 "$fixture_root/.fixture-marker"

cleanup() {
    result=$?
    trap - EXIT HUP INT TERM
    case "$fixture_root" in /root/.nanabox-install-linux-helpers.*) ;; *)
        echo "Refusing cleanup outside the test fixture: $fixture_root" >&2
        exit 1
        ;;
    esac
    if [ ! -d "$fixture_root" ] || [ -L "$fixture_root" ] ||
       [ "$(stat -c %u "$fixture_root")" != 0 ] ||
       [ "$(stat -c %a "$fixture_root")" != 700 ] ||
       [ ! -f "$fixture_root/.fixture-marker" ] || [ -L "$fixture_root/.fixture-marker" ] ||
       [ "$(cat "$fixture_root/.fixture-marker")" != "$fixture_name" ]; then
        echo "Refusing cleanup because fixture ownership/identity changed: $fixture_root" >&2
        exit 1
    fi
    rm -rf -- "$fixture_root"
    exit "$result"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

case "$fixture_root" in /*) ;; *) echo "Fixture path is not absolute: $fixture_root" >&2; exit 1 ;; esac
[ "$(CDPATH= cd -- "$fixture_root" && pwd -P)" = "$fixture_root" ] || {
    echo "Fixture path is not canonical: $fixture_root" >&2; exit 1;
}

extract_function() {
    name=$1
    case "$name" in
        protected) start='protected() ('; closing_line=')' ;;
        regular|stage_file) start="$name() {"; closing_line='}' ;;
        *) echo "Unknown helper requested: $name" >&2; return 1 ;;
    esac
    awk -v start="$start" -v closing_line="$closing_line" '
        $0 == start { copying=1 }
        copying { print }
        copying && $0 == closing_line { found=1; exit }
        END { if (!found) exit 1 }
    ' "$installer"
}

helper_file=$fixture_root/helpers.sh
for helper in protected regular stage_file; do
    extract_function "$helper" >> "$helper_file" || {
        echo "Cannot extract $helper from the production installer." >&2
        exit 1
    }
done
sh -n "$helper_file"
. "$helper_file"

fail() { echo "FAIL: $*" >&2; exit 1; }
ok() { printf 'ok - %s\n' "$1"; }
checks=0
expect_rejected() {
    label=$1
    helper=$2
    shift 2
    # Run under a fresh shell with `set -e` active at the call site. Calling a
    # function from this test's `if` would suppress errexit inside stage_file,
    # unlike the production installer loop that invokes it as a simple command.
    if sh -eu -c '. "$1"; owner=$2; shift 2; "$@"' sh "$helper_file" "$owner" "$helper" "$@"; then
        fail "$label was accepted"
    fi
    checks=$((checks + 1))
    ok "$label rejected"
}
assert_unchanged() {
    file=$1
    old_hash=$2
    old_mode=$3
    [ "$(sha256sum "$file" | awk '{print $1}')" = "$old_hash" ] || fail "$file changed after rejected operation"
    [ "$(stat -c %a "$file")" = "$old_mode" ] || fail "$file mode changed after rejected operation"
    checks=$((checks + 1))
    ok "$file unchanged after rejection"
}

mkdir -p "$fixture_root/package" "$fixture_root/target" "$fixture_root/etc/nanabox-guest"
chmod 0755 "$fixture_root/package" "$fixture_root/target" "$fixture_root/etc" "$fixture_root/etc/nanabox-guest"
source_file=$fixture_root/package/payload
owner=$fixture_root/etc/nanabox-guest/owner
target=$fixture_root/target/component
printf 'new authenticated fixture payload\n' > "$source_file"
printf 'NanaBox test owner\n' > "$owner"
printf 'old executable payload\n' > "$target"
chmod 0755 "$source_file" "$target"
chmod 0644 "$owner"

# `protected` must not overwrite caller state while walking ancestor paths.
path=caller-path-sentinel
mode=caller-mode-sentinel
protected "$target"
[ "$path" = caller-path-sentinel ] || fail 'protected changed caller path variable'
[ "$mode" = caller-mode-sentinel ] || fail 'protected changed caller mode variable'
checks=$((checks + 1))
ok 'protected preserves caller path/mode variables'

# Exercise replacement of existing targets, where `regular` invokes `protected`.
# The existing mode deliberately differs from each requested staging mode.
stage_file "$source_file" "$target" 0644
[ "$(stat -c %a "$target")" = 644 ] || fail 'existing 0755 target did not receive requested 0644 mode'
[ "$(cat "$target")" = 'new authenticated fixture payload' ] || fail '0644 staging content mismatch'
[ "$path" = caller-path-sentinel ] && [ "$mode" = caller-mode-sentinel ] || fail '0644 staging changed caller path/mode variables'
checks=$((checks + 1))
ok 'existing 0755 target is replaced with requested 0644 mode'

stage_file "$source_file" "$target" 0755
[ "$(stat -c %a "$target")" = 755 ] || fail 'existing 0644 target did not receive requested 0755 mode'
[ "$(cat "$target")" = 'new authenticated fixture payload' ] || fail '0755 staging content mismatch'
[ "$path" = caller-path-sentinel ] && [ "$mode" = caller-mode-sentinel ] || fail '0755 staging changed caller path/mode variables'
checks=$((checks + 1))
ok 'existing 0644 target is replaced with requested 0755 mode'

# Unsafe ancestor permissions must be rejected before staging writes anything.
unsafe_dir=$fixture_root/unsafe-parent
mkdir -p "$unsafe_dir"
chmod 0775 "$unsafe_dir"
unsafe_target=$unsafe_dir/component
printf 'protected original\n' > "$unsafe_target"
chmod 0644 "$unsafe_target"
unsafe_hash=$(sha256sum "$unsafe_target" | awk '{print $1}')
expect_rejected 'group-writable ancestor' protected "$unsafe_target"
expect_rejected 'stage below group-writable ancestor' stage_file "$source_file" "$unsafe_target" 0755
assert_unchanged "$unsafe_target" "$unsafe_hash" 644

# A symlink target and a multiply-linked target are both refused before cp/mv.
symlink_sentinel=$fixture_root/target/symlink-sentinel
symlink_target=$fixture_root/target/symlink-component
printf 'symlink sentinel\n' > "$symlink_sentinel"
chmod 0644 "$symlink_sentinel"
ln -s "$symlink_sentinel" "$symlink_target"
sentinel_hash=$(sha256sum "$symlink_sentinel" | awk '{print $1}')
expect_rejected 'symlink target' stage_file "$source_file" "$symlink_target" 0755
assert_unchanged "$symlink_sentinel" "$sentinel_hash" 644
[ -L "$symlink_target" ] || fail 'rejected symlink target was replaced'
checks=$((checks + 1))
ok 'rejected symlink target remains intact'

hardlink_target=$fixture_root/target/hardlink-component
hardlink_sentinel=$fixture_root/target/hardlink-sentinel
printf 'hardlink sentinel\n' > "$hardlink_sentinel"
chmod 0644 "$hardlink_sentinel"
ln "$hardlink_sentinel" "$hardlink_target"
hardlink_hash=$(sha256sum "$hardlink_sentinel" | awk '{print $1}')
expect_rejected 'multiply-linked target' stage_file "$source_file" "$hardlink_target" 0755
assert_unchanged "$hardlink_sentinel" "$hardlink_hash" 644

printf 'PASS: extracted production installer helper fixture (%s assertions)\n' "$checks"
