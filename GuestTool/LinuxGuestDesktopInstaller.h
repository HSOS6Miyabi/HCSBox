#pragma once

// Optional desktop entry point for the Linux Guest Tool ISO. CLI remains
// available when the guest does not trust launchers from removable media.
inline constexpr char LinuxGuestDesktopEntry[] = R"desktop([Desktop Entry]
Type=Application
Name=Install HCSBox Guest Tool
Name[zh_CN]=安装 HCSBox 客体工具
Comment=Install or update Guest Tool from the mounted HCSBox installer
Terminal=true
Exec=/bin/sh -c "case \\"\\$1\\" in /*) exec /bin/sh \\"\\$(dirname -- \\"\\$1\\")/launch-install.sh\\" ;; *) echo 'Open the launcher from the mounted installer, or run sudo sh install.sh there.' >&2; exit 1 ;; esac" hcsbox-guest-tool %k
)desktop";

inline constexpr char LinuxGuestDesktopLauncher[] = R"shell(#!/bin/sh
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
media=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
verify_and_install=$(cat <<'VERIFY'
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
media=$1
mode=$2
fail() {
    echo 'This launcher requires the original, read-only HCSBox installer media at a protected mount path.' >&2
    echo 'Use your guest administrator account and run sudo sh install.sh from the mounted media instead.' >&2
    exit 1
}
case "$media" in /*) ;; *) fail ;; esac
for file in "$media/install.sh" "$media/tools.tgz"; do
    [ -f "$file" ] && [ ! -L "$file" ] || fail
    info=$(findmnt -rn -o FSTYPE,OPTIONS --target "$file") || fail
    IFS=' ' read -r fs options <<INFO
$info
INFO
    case "$fs:,$options," in iso9660:*,ro,*|udf:*,ro,*) ;; *) fail ;; esac
    path=$file
    while :; do
        [ ! -L "$path" ] || fail
        ownership=$(stat -c '%u:%a' -- "$path") || fail
        case "$ownership" in 0:*) ;; *) fail ;; esac
        permissions=${ownership#*:}
        case "$permissions" in ''|*[!0-7]*) fail ;; esac
        [ $((0$permissions & 0022)) -eq 0 ] || fail
        [ "$path" != / ] || break
        path=$(dirname -- "$path")
    done
done
if [ "$mode" = install ]; then
    exec /bin/sh "$media/install.sh"
fi
VERIFY
)
status=0
if /bin/sh -c "$verify_and_install" hcsbox-verified-install "$media" check; then
    if [ "$(id -u)" -ne 0 ] && ! command -v sudo >/dev/null 2>&1; then
        echo 'Administrator access is required. Sign in as an administrator and run sh install.sh from this media.' >&2
        status=1
    else
        printf 'Install or update HCSBox Guest Tool in this guest? [y/N] '
        if IFS= read -r answer; then
            case "$answer" in
                y|Y|yes|YES)
                    if [ "$(id -u)" = 0 ]; then
                        /bin/sh -c "$verify_and_install" hcsbox-verified-install "$media" install || status=$?
                    else
                        sudo -- /bin/sh -c "$verify_and_install" hcsbox-verified-install "$media" install || status=$?
                    fi
                    ;;
                *) echo 'Installation cancelled.' ;;
            esac
        fi
    fi
else
    status=1
fi
if [ -t 0 ]; then
    printf 'Press Enter to close. '
    IFS= read -r unused || :
fi
exit "$status"
)shell";
