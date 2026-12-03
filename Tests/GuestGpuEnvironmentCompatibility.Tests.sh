#!/bin/sh
# Isolated tests for GuestGpuEnvironmentCompatibility.sh. This test remaps every
# absolute /etc and /proc path in a private source copy; it never edits WSL's
# real profile or loader configuration.
set -eu

script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo_dir=$(CDPATH= cd -- "$script_dir/.." && pwd)
source_hook=${repo_dir}/GuestTool/GuestGpuEnvironmentCompatibility.sh
[ "$(id -u)" = 0 ] || { echo 'Run this isolated test as root.' >&2; exit 1; }
sh -n "$source_hook"

test_root=$(mktemp -d /root/.nanabox-gpu-compat-test.XXXXXXXX)
chmod 0700 "$test_root"
trap 'rm -rf -- "$test_root"' EXIT HUP INT TERM
export NANABOX_TEST_ROOT=$test_root
mkdir -p "$test_root/etc/profile.d" "$test_root/etc/ld.so.conf.d" "$test_root/proc" \
    "$test_root/var/lib/nanabox-gpu/packages" "$test_root/tmp"
chmod 0755 "$test_root/etc" "$test_root/etc/profile.d" "$test_root/etc/ld.so.conf.d" \
    "$test_root/proc" "$test_root/var" "$test_root/var/lib" \
    "$test_root/var/lib/nanabox-gpu" "$test_root/var/lib/nanabox-gpu/packages"

# Test-only source remapping. Canonical package paths in the config remain
# unchanged, while the profile's directory existence check uses the fixture.
sed \
    -e 's|/etc|${NANABOX_TEST_ROOT}/etc|g' \
    -e 's|/proc/mounts|${NANABOX_TEST_ROOT}/proc/mounts|g' \
    -e 's|\[ -d "$nanabox_gpu_bin" \]|[ -d "${NANABOX_TEST_ROOT}$nanabox_gpu_bin" ]|g' \
    "$source_hook" > "$test_root/hook.sh"
sh -n "$test_root/hook.sh"

regular() {
    case "$1" in "$NANABOX_TEST_ROOT"/*) ;; *) echo "Unsafe test path: $1" >&2; return 1 ;; esac
    [ -f "$1" ] && [ ! -L "$1" ] && [ "$(stat -c %h "$1")" = 1 ] || return 1
    protected "$1"
}
protected() {
    case "$1" in "$NANABOX_TEST_ROOT"|"$NANABOX_TEST_ROOT"/*) ;; *) echo "Unsafe protected path: $1" >&2; return 1 ;; esac
    local_path=$1
    while [ "$local_path" != "$NANABOX_TEST_ROOT" ]; do
        [ -e "$local_path" ] && [ ! -L "$local_path" ] && [ "$(stat -c %u "$local_path")" = 0 ] || return 1
        local_mode=$(stat -c %a "$local_path")
        [ $((0$local_mode & 0022)) -eq 0 ] || return 1
        local_path=$(dirname -- "$local_path")
    done
    [ "$(stat -c %u "$NANABOX_TEST_ROOT")" = 0 ] && [ "$(stat -c %a "$NANABOX_TEST_ROOT")" = 700 ]
}
. "$test_root/hook.sh"

fail() { echo "FAIL: $*" >&2; exit 1; }
ok() { printf 'ok - %s\n' "$1"; }
reset_fixture() {
    rm -f "$test_root/etc/profile" "$test_root/etc/ld.so.conf" \
        "$test_root/etc/ld.so.conf.d/90-nanabox-gpu-package.conf" \
        "$test_root/etc/profile.d/nanabox-gpu.sh" "$test_root/proc/mounts"
    : > "$test_root/etc/profile"; chmod 0644 "$test_root/etc/profile"
    : > "$test_root/etc/ld.so.conf"; chmod 0644 "$test_root/etc/ld.so.conf"
    : > "$test_root/proc/mounts"
}
assert_eq() { [ "$1" = "$2" ] || fail "$3 (expected '$2', got '$1')"; }
assert_rejected_unchanged() {
    before=$(sha256sum "$test_root/etc/profile" | awk '{print $1}')
    if nanabox_gpu_compat_file "$test_root/etc/profile" profile true 2>"$test_root/tmp/reject.err"; then
        fail "accepted unsafe profile case: $1"
    fi
    after=$(sha256sum "$test_root/etc/profile" | awk '{print $1}')
    assert_eq "$after" "$before" "$1 modified the profile"
}

# Ensure the test itself cannot have touched the real system profile.
real_profile_before=$(sha256sum /etc/profile | awk '{print $1}')

# Live 9p compatibility: only the mounted WSL library path is exported and it
# appears once even when a login profile is sourced repeatedly.
reset_fixture
printf '# Managed by NanaBox GuestTool\n' > "$test_root/etc/profile.d/nanabox-gpu.sh"
chmod 0644 "$test_root/etc/profile.d/nanabox-gpu.sh"
printf 'none /usr/lib/wsl/lib 9p ro 0 0\n' > "$test_root/proc/mounts"
nanabox_gpu_compat_block profile > "$test_root/etc/profile"
PATH=/usr/bin; LD_LIBRARY_PATH=; LIBRARY_PATH=; export PATH LD_LIBRARY_PATH LIBRARY_PATH
. "$test_root/etc/profile"
. "$test_root/etc/profile"
case ":$PATH:" in *:/usr/lib/wsl/lib:*) ;; *) fail 'live PATH export missing' ;; esac
case ":$LD_LIBRARY_PATH:" in *:/usr/lib/wsl/lib:*) ;; *) fail 'live loader export missing' ;; esac
assert_eq "$(printf '%s' "$PATH" | awk -F: '{n=0;for(i=1;i<=NF;i++)if($i=="/usr/lib/wsl/lib")n++;print n}')" 1 'live PATH duplication'
assert_eq "$(printf '%s' "$LD_LIBRARY_PATH" | awk -F: '{n=0;for(i=1;i<=NF;i++)if($i=="/usr/lib/wsl/lib")n++;print n}')" 1 'live loader duplication'
ok 'live Plan9 environment and repeated login'


# Managed read-only mount policy: v3 accepts only exactly one RO 9p/overlay
# mount at the WSL library path and a root-owned managed profile marker.
for mount_type in 9p overlay; do
    reset_fixture
    printf '# Managed by NanaBox GuestTool\n' > "$test_root/etc/profile.d/nanabox-gpu.sh"
    chmod 0644 "$test_root/etc/profile.d/nanabox-gpu.sh"
    printf 'none /usr/lib/wsl/lib %s ro 0 0\n' "$mount_type" > "$test_root/proc/mounts"
    nanabox_gpu_compat_block profile > "$test_root/etc/profile"
    PATH=/usr/bin; LD_LIBRARY_PATH=; LIBRARY_PATH=; export PATH LD_LIBRARY_PATH LIBRARY_PATH
    . "$test_root/etc/profile"
    case ":$PATH:" in *:/usr/lib/wsl/lib:*) ;; *) fail "managed RO $mount_type PATH export missing" ;; esac
    case ":$LD_LIBRARY_PATH:" in *:/usr/lib/wsl/lib:*) ;; *) fail "managed RO $mount_type loader export missing" ;; esac
done
ok 'managed RO 9p and overlay accepted'

for mount_line in \
    'none /usr/lib/wsl/lib 9p rw 0 0' \
    'none /usr/lib/wsl/lib overlay rw 0 0'; do
    reset_fixture
    printf '# Managed by NanaBox GuestTool\n' > "$test_root/etc/profile.d/nanabox-gpu.sh"
    chmod 0644 "$test_root/etc/profile.d/nanabox-gpu.sh"
    printf '%s\n' "$mount_line" > "$test_root/proc/mounts"
    nanabox_gpu_compat_block profile > "$test_root/etc/profile"
    PATH=/usr/bin; LD_LIBRARY_PATH=; LIBRARY_PATH=; export PATH LD_LIBRARY_PATH LIBRARY_PATH
    . "$test_root/etc/profile"
    assert_eq "$PATH" /usr/bin 'writable GPU mount changed PATH'
    assert_eq "$LD_LIBRARY_PATH" '' 'writable GPU mount changed loader path'
done
reset_fixture
printf '# Foreign profile\n' > "$test_root/etc/profile.d/nanabox-gpu.sh"
chmod 0644 "$test_root/etc/profile.d/nanabox-gpu.sh"
printf 'none /usr/lib/wsl/lib 9p ro 0 0\n' > "$test_root/proc/mounts"
nanabox_gpu_compat_block profile > "$test_root/etc/profile"
PATH=/usr/bin; LD_LIBRARY_PATH=; LIBRARY_PATH=; export PATH LD_LIBRARY_PATH LIBRARY_PATH
. "$test_root/etc/profile"
assert_eq "$LD_LIBRARY_PATH" '' 'unmanaged profile marker enabled live GPU path'
ok 'writable mounts and unmanaged profile rejected'
# The offline config contains bounded directory data, never executable shell.
reset_fixture
package_id=0123456789abcdef0123456789abcdef
package_root="$test_root/var/lib/nanabox-gpu/packages/$package_id/linux"
mkdir -p "$package_root/lib64/vendor" "$package_root/lib" "$package_root/bin"
chmod -R 0755 "$test_root/var/lib/nanabox-gpu/packages"
printf '# Managed by NanaBox GPU Deployment v1\n/var/lib/nanabox-gpu/packages/%s/linux/lib64/vendor\n/var/lib/nanabox-gpu/packages/%s/linux/lib\n' \
    "$package_id" "$package_id" > "$test_root/etc/ld.so.conf.d/90-nanabox-gpu-package.conf"
chmod 0644 "$test_root/etc/ld.so.conf.d/90-nanabox-gpu-package.conf"
nanabox_gpu_compat_block profile > "$test_root/etc/profile"
PATH=/usr/bin; LD_LIBRARY_PATH=; LIBRARY_PATH=; export PATH LD_LIBRARY_PATH LIBRARY_PATH
. "$test_root/etc/profile"; . "$test_root/etc/profile"
expected_dirs="/var/lib/nanabox-gpu/packages/$package_id/linux/lib64/vendor:/var/lib/nanabox-gpu/packages/$package_id/linux/lib"
assert_eq "$LD_LIBRARY_PATH" "$expected_dirs" 'offline loader directories'
assert_eq "$LIBRARY_PATH" "$expected_dirs" 'offline compiler directories'
assert_eq "$(printf '%s' "$PATH" | awk -F: -v p="/var/lib/nanabox-gpu/packages/$package_id/linux/bin" '{n=0;for(i=1;i<=NF;i++)if($i==p)n++;print n}')" 1 'offline PATH duplication'
ok 'offline multi-directory package export'

# Install idempotently, exact v1 block migration, and owned-only removal.
reset_fixture
printf 'before\nafter\n' > "$test_root/etc/profile"
nanabox_gpu_compat_enable
cp "$test_root/etc/profile" "$test_root/tmp/once"
nanabox_gpu_compat_enable
cmp -s "$test_root/tmp/once" "$test_root/etc/profile" || fail 'enable was not idempotent'
grep -Fqx '# BEGIN NanaBox GuestTool GPU profile compatibility v3' "$test_root/etc/profile" || fail 'v3 block missing'
grep -Fqx 'before' "$test_root/etc/profile" && grep -Fqx 'after' "$test_root/etc/profile" || fail 'surrounding content lost'
reset_fixture
printf 'before\n' > "$test_root/etc/profile"
nanabox_gpu_compat_block profile-v1 >> "$test_root/etc/profile"
printf 'after\n' >> "$test_root/etc/profile"
nanabox_gpu_compat_file "$test_root/etc/profile" profile true
grep -Fqx '# BEGIN NanaBox GuestTool GPU profile compatibility v3' "$test_root/etc/profile" || fail 'v1 was not migrated to v3'
! grep -Fq 'compatibility v1' "$test_root/etc/profile" || fail 'v1 marker remains after migration'
nanabox_gpu_compat_file "$test_root/etc/profile" profile false
grep -Fqx before "$test_root/etc/profile" && grep -Fqx after "$test_root/etc/profile" || fail 'disable removed surrounding text'
! grep -Fq 'NanaBox GuestTool GPU profile compatibility' "$test_root/etc/profile" || fail 'disable left owned block'
printf 'before\nafter\n' > "$test_root/tmp/expected-v1-surrounding"
cmp -s "$test_root/tmp/expected-v1-surrounding" "$test_root/etc/profile" || fail 'v1 migration/uninstall changed surrounding bytes'
ok 'idempotent install, exact v1 migration, and owned removal'
reset_fixture
printf 'before\n' > "$test_root/etc/profile"
nanabox_gpu_compat_block profile-v2 >> "$test_root/etc/profile"
printf 'after\n' >> "$test_root/etc/profile"
nanabox_gpu_compat_file "$test_root/etc/profile" profile true
grep -Fqx '# BEGIN NanaBox GuestTool GPU profile compatibility v3' "$test_root/etc/profile" || fail 'v2 was not migrated to v3'
! grep -Fq 'compatibility v2' "$test_root/etc/profile" || fail 'v2 marker remains after migration'
nanabox_gpu_compat_file "$test_root/etc/profile" profile false
printf 'before\nafter\n' > "$test_root/tmp/expected-v2-surrounding"
cmp -s "$test_root/tmp/expected-v2-surrounding" "$test_root/etc/profile" || fail 'v2 migration/uninstall changed surrounding bytes'
ok 'exact v2 migration to v3 and uninstall byte preservation'

# Reject edited, duplicate/mixed, unknown-version, and dangerous offline data.
reset_fixture
nanabox_gpu_compat_block profile-v1 > "$test_root/etc/profile"
sed 's|export PATH=|export PATHX=|' "$test_root/etc/profile" > "$test_root/tmp/edited"
mv "$test_root/tmp/edited" "$test_root/etc/profile"
assert_rejected_unchanged edited-v1
reset_fixture
nanabox_gpu_compat_block profile > "$test_root/etc/profile"
cat "$test_root/etc/profile" > "$test_root/etc/profile.dup"
cat "$test_root/etc/profile" >> "$test_root/etc/profile.dup"
cat "$test_root/etc/profile.dup" > "$test_root/etc/profile"
assert_rejected_unchanged duplicate-markers
reset_fixture
nanabox_gpu_compat_block profile-v1 > "$test_root/etc/profile"
nanabox_gpu_compat_block profile >> "$test_root/etc/profile"
assert_rejected_unchanged mixed-version-markers
reset_fixture
printf '# BEGIN NanaBox GuestTool GPU profile compatibility v9\nforeign\n# END NanaBox GuestTool GPU profile compatibility v9\n' > "$test_root/etc/profile"
assert_rejected_unchanged unknown-version
reset_fixture
package_id=0123456789abcdef0123456789abcdef
other_id=abcdef0123456789abcdef0123456789
config="$test_root/etc/ld.so.conf.d/90-nanabox-gpu-package.conf"
printf '# Managed by NanaBox GuestTool\n' > "$test_root/etc/profile.d/nanabox-gpu.sh"; chmod 0644 "$test_root/etc/profile.d/nanabox-gpu.sh"
printf '# Managed by NanaBox GPU Deployment v1\n/var/lib/nanabox-gpu/packages/%s/linux/lib\n/var/lib/nanabox-gpu/packages/%s/linux/lib\n' "$package_id" "$other_id" > "$config"
chmod 0644 "$config"
nanabox_gpu_compat_block profile > "$test_root/etc/profile"
PATH=/usr/bin; LD_LIBRARY_PATH=; LIBRARY_PATH=; export PATH LD_LIBRARY_PATH LIBRARY_PATH
. "$test_root/etc/profile"
assert_eq "$LD_LIBRARY_PATH" '' 'multi-package input exported data'
printf '# Managed by NanaBox GPU Deployment v1\n/var/lib/nanabox-gpu/packages/%s/linux/lib/../../evil\n' "$package_id" > "$config"
. "$test_root/etc/profile"
assert_eq "$LD_LIBRARY_PATH" '' 'traversal input exported data'
printf '# Managed by NanaBox GPU Deployment v1\n$(touch %s/payload-ran)\n' "$test_root" > "$config"
. "$test_root/etc/profile"
[ ! -e "$test_root/payload-ran" ] || fail 'untrusted payload was executed'
printf '# Managed by NanaBox GPU Deployment v1\n' > "$config"
i=0; while [ "$i" -lt 513 ]; do printf '/var/lib/nanabox-gpu/packages/%s/linux/lib\n' "$package_id" >> "$config"; i=$((i+1)); done
. "$test_root/etc/profile"
assert_eq "$LD_LIBRARY_PATH" '' 'over-bound input exported data'
printf '# Managed by NanaBox GPU Deployment v1\n/var/lib/nanabox-gpu/packages/%s/linux/%s\n' "$package_id" "$(awk 'BEGIN{for(i=0;i<4100;i++)printf "a"}')" > "$config"
. "$test_root/etc/profile"
assert_eq "$LD_LIBRARY_PATH" '' 'overlong input exported data'
chmod 0664 "$config"
. "$test_root/etc/profile"
assert_eq "$LD_LIBRARY_PATH" '' 'group-writable config exported data'
ok 'invalid markers and hostile/untrusted offline configuration fail closed'

real_profile_after=$(sha256sum /etc/profile | awk '{print $1}')
assert_eq "$real_profile_after" "$real_profile_before" 'real /etc/profile changed during test'
ok 'real WSL profile remained unchanged'
printf 'PASS: Guest GPU environment compatibility\n'
