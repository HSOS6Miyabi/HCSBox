#!/bin/sh
# Run inside a Linux guest with systemd, after installing the core GuestTool.
set -eu
systemd_property() (
    property=$1
    unit_name=$2
    case "$property" in FragmentPath) ;; *) return 1 ;; esac
    output=$(systemctl show --property="$property" "$unit_name") || return 1
    case "$output" in "$property="*) ;; *) return 1 ;; esac
    value=${output#*=}
    case "$value" in *'
'*) return 1 ;; esac
    printf '%s\n' "$value"
)
if [ "$(id -u)" -ne 0 ]; then echo 'Run as root inside the guest.' >&2; exit 1; fi
# The portable supervisor and the legacy service share installed binaries.
# Never overlay a portable or interrupted portable installation with legacy units.
for portable_metadata in /etc/nanabox-guest/owner /etc/nanabox-guest/install-state.json; do
    if [ -e "$portable_metadata" ] || [ -L "$portable_metadata" ]; then
        echo 'A portable Guest Tool installation is present. Use the portable package installer to update or repair it.' >&2
        exit 1
    fi
done
source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
executable="$source_dir/nanabox-guest-files"
case "$(uname -m)" in
    aarch64|arm64)
        if [ -f "$source_dir/linux-arm64/nanabox-guest-files" ]; then
            executable="$source_dir/linux-arm64/nanabox-guest-files"
        fi ;;
esac
write=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --allow-write) write=1 ;;
        --executable)
            shift
            [ "$#" -gt 0 ] || { echo '--executable requires a path.' >&2; exit 2; }
            executable=$1 ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done
command -v systemctl >/dev/null || { echo 'This installer requires systemd.' >&2; exit 1; }
[ -f "$executable" ] && [ ! -L "$executable" ] || {
    echo 'Provide a regular executable guest filesystem server.' >&2; exit 1;
}

assert_directory() {
    [ -d "$1" ] && [ ! -L "$1" ] || { echo "Unsafe directory: $1" >&2; exit 1; }
    [ "$(stat -c %u -- "$1")" = 0 ] || { echo "Directory is not root-owned: $1" >&2; exit 1; }
    mode=$(stat -c %a -- "$1")
    [ $((0$mode & 0022)) -eq 0 ] || { echo "Directory is writable by other users: $1" >&2; exit 1; }
}
for directory in / /opt /opt/nanabox-gns /etc /etc/systemd /etc/systemd/system; do
    assert_directory "$directory"
done
[ -x /opt/nanabox-gns/nanabox-guest-tool ] || { echo 'Install the core GuestTool first.' >&2; exit 1; }
unit=/etc/systemd/system/nanabox-guest-files.service
target=/opt/nanabox-gns/nanabox-guest-files
marker='# Managed by NanaBox Guest Filesystem'
for file in "$unit" "$target"; do
    if [ -L "$file" ] || { [ -e "$file" ] && [ ! -f "$file" ]; }; then
        echo "Unsafe installation destination: $file" >&2; exit 1
    fi
done
if [ -e "$unit" ] && ! grep -Fxq "$marker" "$unit"; then
    echo 'The filesystem service unit belongs to another installation.' >&2; exit 1
fi
# Refuse a differently located service rather than stopping a foreign unit.
fragment=$(systemd_property FragmentPath nanabox-guest-files.service) || { echo 'Cannot establish the systemd service identity.' >&2; exit 1; }
if [ -n "$fragment" ] && { [ "$fragment" != "$unit" ] || [ ! -e "$unit" ]; }; then
    echo 'The filesystem service name is already used by another unit.' >&2; exit 1
fi

service=nanabox-guest-files.service
staged_binary=
staged_unit=
previous_binary=
previous_unit=
previous_enabled=disabled
previous_active=inactive
stopping_previous=0
replacing=0
committed=0
restore_filesystem() {
    failed=0
    if [ -e "$unit" ]; then
        # Do not remove pre-existing enablement links from an enabled unit.
        if [ "$previous_enabled" = enabled ]; then
            systemctl stop "$service" || return 1
        else
            systemctl disable --now "$service" || return 1
        fi
    fi
    if [ -n "$previous_binary" ]; then
        if mv -f -- "$previous_binary" "$target"; then previous_binary=; else failed=1; fi
    else
        rm -f -- "$target" || failed=1
    fi
    if [ -n "$previous_unit" ]; then
        if mv -f -- "$previous_unit" "$unit"; then previous_unit=; else failed=1; fi
    else
        rm -f -- "$unit" || failed=1
    fi
    if systemctl daemon-reload; then
        if [ "$previous_enabled" = enabled ]; then systemctl enable "$service" || failed=1; fi
        if [ "$previous_active" = active ]; then systemctl start "$service" || failed=1; fi
    else
        failed=1
    fi
    return "$failed"
}
cleanup() {
    result=$?
    trap - EXIT
    trap '' HUP INT TERM
    set +e
    recovered=1
    if [ "$replacing" -eq 1 ] && [ "$committed" -eq 0 ]; then
        if restore_filesystem; then
            echo 'Guest filesystem installation failed; restored the prior installation.' >&2
        else
            recovered=0
            echo 'Guest filesystem installation failed and rollback requires repair.' >&2
            if [ -n "$previous_binary" ]; then printf 'Preserved binary backup: %s\n' "$previous_binary" >&2; fi
            if [ -n "$previous_unit" ]; then printf 'Preserved service backup: %s\n' "$previous_unit" >&2; fi
        fi
    elif [ "$stopping_previous" -eq 1 ] && [ "$previous_active" = active ]; then
        # A signal or failed stop can arrive after systemd stopped the old
        # process but before the first replacement. Its files are untouched.
        if systemctl start "$service"; then
            echo 'Guest filesystem installation failed; restarted the unchanged prior service.' >&2
        else
            echo 'Guest filesystem installation stopped before replacing any files; restart the prior service manually.' >&2
        fi
    fi
    if [ -n "$staged_binary" ]; then rm -f -- "$staged_binary"; fi
    if [ -n "$staged_unit" ]; then rm -f -- "$staged_unit"; fi
    if [ "$recovered" -eq 1 ]; then
        if [ -n "$previous_binary" ]; then rm -f -- "$previous_binary"; fi
        if [ -n "$previous_unit" ]; then rm -f -- "$previous_unit"; fi
    fi
    exit "$result"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
staged_binary=$(mktemp /opt/nanabox-gns/.guest-files.XXXXXXXX)
install -o root -g root -m 0755 -- "$executable" "$staged_binary"
"$staged_binary" -h >/dev/null 2>&1
staged_unit=$(mktemp /etc/systemd/system/.nanabox-guest-files.XXXXXXXX)
options='-all-roots'
capabilities=CAP_DAC_READ_SEARCH
if [ "$write" -eq 1 ]; then
    options="$options -allow-write"
    capabilities='CAP_DAC_READ_SEARCH CAP_DAC_OVERRIDE CAP_FOWNER'
fi
{
    printf '%s\n' "$marker"
    printf '%s\n' '[Unit]' 'Description=NanaBox Guest Filesystem' 'After=local-fs.target' '' '[Service]' 'Type=simple'
    printf 'ExecStart=/opt/nanabox-gns/nanabox-guest-files %s\n' "$options"
    printf '%s\n' 'User=root' 'Restart=on-failure' 'RestartSec=5' 'TimeoutStopSec=30' 'NoNewPrivileges=true' 'RestrictAddressFamilies=AF_UNIX AF_VSOCK'
    printf 'CapabilityBoundingSet=%s\n' "$capabilities"
    # The read-only service also receives a read-only view of the guest tree.
    if [ "$write" -eq 0 ]; then printf '%s\n' 'ReadOnlyPaths=/'; fi
    printf '%s\n' '' '[Install]' 'WantedBy=multi-user.target'
} > "$staged_unit"
chown root:root "$staged_unit"
chmod 0644 "$staged_unit"
if [ -e "$unit" ]; then
    [ "$fragment" = "$unit" ] || { echo 'The existing filesystem service is not loaded; repair it before upgrading.' >&2; exit 1; }
    previous_enabled=$(systemctl is-enabled "$service" || true)
    previous_active=$(systemctl is-active "$service" || true)
    case "$previous_enabled" in enabled|disabled) ;; *) echo 'Cannot preserve the existing filesystem enablement state.' >&2; exit 1 ;; esac
    case "$previous_active" in active|inactive) ;; *) echo 'Cannot preserve the existing filesystem activity state.' >&2; exit 1 ;; esac
    previous_unit=$(mktemp /etc/systemd/system/.nanabox-guest-files-backup.XXXXXXXX)
    cp -p -- "$unit" "$previous_unit"
fi
if [ -e "$target" ]; then
    previous_binary=$(mktemp /opt/nanabox-gns/.guest-files-backup.XXXXXXXX)
    cp -p -- "$target" "$previous_binary"
fi
if [ -e "$unit" ]; then
    stopping_previous=1
    if ! systemctl stop "$service"; then
        echo 'Could not stop the existing filesystem service; did not replace its files.' >&2
        exit 1
    fi
fi
replacing=1
stopping_previous=0
# Both moves replace directory entries on the same filesystem, avoiding writes
# through an existing hard link. Do not remove exported guest data on failure.
mv -f -- "$staged_binary" "$target"
staged_binary=
mv -f -- "$staged_unit" "$unit"
staged_unit=
systemctl daemon-reload
systemctl enable --now nanabox-guest-files.service
systemctl is-active --quiet nanabox-guest-files.service
committed=1
echo 'Guest filesystem service installed. Access is read-only unless explicitly enabled.'
