#!/bin/sh
# Remove only the owned portable service layout. Guest data and logs remain.
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
systemd_property() (
    property=$1
    unit_name=$2
    case "$property" in FragmentPath|DropInPaths) ;; *) return 1 ;; esac
    output=$(systemctl show --property="$property" "$unit_name") || return 1
    case "$output" in "$property="*) ;; *) return 1 ;; esac
    value=${output#*=}
    case "$value" in *'
'*) return 1 ;; esac
    printf '%s\n' "$value"
)
[ "$(id -u)" = 0 ] || { echo 'Run as root inside the guest.' >&2; exit 1; }
protected() {
    path=$1
    while [ -n "$path" ]; do
        [ -e "$path" ] && [ ! -L "$path" ] && [ "$(stat -c %u "$path")" = 0 ] || { echo 'Untrusted guest service storage.' >&2; exit 1; }
        mode=$(stat -c %a "$path"); case "$mode" in ''|*[!0-7]*) exit 1 ;; esac
        [ $((0$mode & 0022)) -eq 0 ] || { echo 'Guest service storage permits untrusted writes.' >&2; exit 1; }
        [ "$path" != / ] || break; path=$(dirname -- "$path")
    done
}
regular() {
    [ -f "$1" ] && [ ! -L "$1" ] && [ "$(stat -c %h "$1")" = 1 ] || { echo 'Refusing a nonregular or linked service component.' >&2; exit 1; }
    protected "$1"
}
regular /etc/nanabox-guest/owner
[ "$(cat /etc/nanabox-guest/owner)" = 'NanaBox.GuestServices.v1' ] || { echo 'This is not an owned portable guest installation.' >&2; exit 1; }
regular /etc/nanabox-guest/backend
backend=$(cat /etc/nanabox-guest/backend)
unit=/etc/systemd/system/nanabox-guest-bundle.service
maintenance=/etc/systemd/system/nanabox-guest-maintenance@.service
init=/etc/init.d/nanabox-guest
for service in "$unit" "$maintenance" "$init"; do
    if [ -e "$service" ] || [ -L "$service" ]; then regular "$service"; grep -Fxq '# Managed by NanaBox Guest Services v1' "$service" || { echo 'A foreign startup registration was retained.' >&2; exit 1; }; fi
done
case "$backend" in
    systemd)
        [ -f "$unit" ] || { echo 'The owned systemd unit is missing.' >&2; exit 1; }
        fragment=$(systemd_property FragmentPath nanabox-guest-bundle.service) || { echo 'Cannot establish the systemd service identity.' >&2; exit 1; }
        [ "$fragment" = "$unit" ] || { echo 'The startup service resolves to another unit.' >&2; exit 1; }
        dropins=$(systemd_property DropInPaths nanabox-guest-bundle.service) || { echo 'Cannot establish the systemd drop-in identity.' >&2; exit 1; }
        [ -z "$dropins" ] || { echo 'Customized service drop-ins were retained; resolve them before uninstalling.' >&2; exit 1; } ;;
    openrc|sysv) [ -f "$init" ] || { echo 'The owned init script is missing.' >&2; exit 1; } ;;
    manual) ;;
    *) echo 'Unknown startup backend; no service was stopped.' >&2; exit 1 ;;
esac
for component in nanabox-guest-tool nanabox-guest-supervisor nanabox-guest-files nanabox-plan9 nanabox-guest-service uninstall-guest-package; do regular "/opt/nanabox-gns/$component"; done
if [ -e /run/nanabox-guest/state.json ] || [ -e /run/nanabox-guest/supervisor.lock ]; then
    /opt/nanabox-gns/nanabox-guest-supervisor --status >/dev/null
    /opt/nanabox-gns/nanabox-guest-supervisor --stop
fi
if [ -e /opt/nanabox-gns/gpu-environment-compatibility.sh ] || [ -L /opt/nanabox-gns/gpu-environment-compatibility.sh ]; then
    regular /opt/nanabox-gns/gpu-environment-compatibility.sh
    . /opt/nanabox-gns/gpu-environment-compatibility.sh
    nanabox_gpu_compat_disable
fi
case "$backend" in
    systemd) systemctl disable nanabox-guest-bundle.service ;;
    openrc) rc-update del nanabox-guest default ;;
    sysv) if command -v update-rc.d >/dev/null; then update-rc.d -f nanabox-guest remove; else chkconfig --del nanabox-guest; fi ;;
esac
for metadata in services.json backend install-state.json owner; do
    path="/etc/nanabox-guest/$metadata"
    if [ -e "$path" ] || [ -L "$path" ]; then regular "$path"; rm -f "$path"; fi
done
for component in nanabox-guest-tool nanabox-guest-supervisor nanabox-guest-files nanabox-plan9 nanabox-guest-service uninstall-guest-package gpu-environment-compatibility.sh; do rm -f "/opt/nanabox-gns/$component"; done
if [ -f "$unit" ]; then rm -f "$unit"; fi
if [ -f "$maintenance" ]; then rm -f "$maintenance"; fi
if [ -f "$init" ]; then rm -f "$init"; fi
if command -v systemctl >/dev/null && [ -d /run/systemd/system ]; then systemctl daemon-reload; fi
rmdir /etc/nanabox-guest /opt/nanabox-gns 2>/dev/null || true
echo 'Owned service startup and binaries removed. Exchanged guest files, logs and unrelated files were retained.'
