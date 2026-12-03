#!/bin/sh
# Sourced only by the verified portable installer/uninstaller. Both supply
# regular() and protected() checks; no guest-provided profile is sourced here.

nanabox_gpu_compat_block() {
    case "$1" in
    profile-v1) cat <<'NANABOX_PROFILE'
# BEGIN NanaBox GuestTool GPU profile compatibility v1
if [ -r /etc/profile.d/nanabox-gpu.sh ] && awk '$2=="/usr/lib/wsl/lib" && $3=="9p" {found=1} END {exit !found}' /proc/mounts; then
    case ":${PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export PATH="/usr/lib/wsl/lib${PATH:+:$PATH}" ;; esac
    case ":${LD_LIBRARY_PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export LD_LIBRARY_PATH="/usr/lib/wsl/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ;; esac
    case ":${LIBRARY_PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export LIBRARY_PATH="/usr/lib/wsl/lib${LIBRARY_PATH:+:$LIBRARY_PATH}" ;; esac
fi
# END NanaBox GuestTool GPU profile compatibility v1
NANABOX_PROFILE
        ;;
    profile-v2) cat <<'NANABOX_PROFILE'
# BEGIN NanaBox GuestTool GPU profile compatibility v2
if [ -r /etc/profile.d/nanabox-gpu.sh ] && awk '$2=="/usr/lib/wsl/lib" && $3=="9p" {found=1} END {exit !found}' /proc/mounts; then
    case ":${PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export PATH="/usr/lib/wsl/lib${PATH:+:$PATH}" ;; esac
    case ":${LD_LIBRARY_PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export LD_LIBRARY_PATH="/usr/lib/wsl/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ;; esac
    case ":${LIBRARY_PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export LIBRARY_PATH="/usr/lib/wsl/lib${LIBRARY_PATH:+:$LIBRARY_PATH}" ;; esac
elif [ -f /etc/ld.so.conf.d/90-nanabox-gpu-package.conf ] && [ ! -L /etc/ld.so.conf.d/90-nanabox-gpu-package.conf ]; then
    # Parse bounded directory data. Never source an installed package profile.
    if stat -c '%u:%a' /etc/ld.so.conf.d/90-nanabox-gpu-package.conf 2>/dev/null |
       grep -Eq '^0:[0-7]{1,2}[0145][0145]$'; then
        nanabox_gpu_dirs=$(awk '
            NR==1 {if ($0!="# Managed by NanaBox GPU Deployment v1") exit 1; next}
            NR>513 || length($0)>4096 {exit 1}
            {
                if ($0 !~ /^\/var\/lib\/nanabox-gpu\/packages\/[a-f0-9]+\/linux\/[A-Za-z0-9\/._+@-]+$/ ||
                    $0 ~ /\/\.\.?\/|\/\// || $0 ~ /\/\.\.?$/) exit 1
                split($0, parts, "/")
                if (length(parts[6])!=32 || (id!="" && id!=parts[6])) exit 1
                id=parts[6]; value=value (value=="" ? "" : ":") $0
            }
            END {if (NR<2 || NR>513 || id=="") exit 1; print value}
        ' /etc/ld.so.conf.d/90-nanabox-gpu-package.conf) && {
            case ":${LD_LIBRARY_PATH-}:" in *:"$nanabox_gpu_dirs":*) ;; *) export LD_LIBRARY_PATH="$nanabox_gpu_dirs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ;; esac
            case ":${LIBRARY_PATH-}:" in *:"$nanabox_gpu_dirs":*) ;; *) export LIBRARY_PATH="$nanabox_gpu_dirs${LIBRARY_PATH:+:$LIBRARY_PATH}" ;; esac
            nanabox_gpu_bin=${nanabox_gpu_dirs%%/linux/*}/linux/bin
            if [ -d "$nanabox_gpu_bin" ]; then
                case ":${PATH-}:" in *:"$nanabox_gpu_bin":*) ;; *) export PATH="$nanabox_gpu_bin${PATH:+:$PATH}" ;; esac
            fi
        }
        unset nanabox_gpu_dirs nanabox_gpu_bin
    fi
fi
# END NanaBox GuestTool GPU profile compatibility v2
NANABOX_PROFILE
        ;;
    profile|profile-v3) cat <<'NANABOX_PROFILE'
# BEGIN NanaBox GuestTool GPU profile compatibility v3
if [ -f /etc/profile.d/nanabox-gpu.sh ] && [ ! -L /etc/profile.d/nanabox-gpu.sh ] &&
   stat -c '%u:%a' /etc/profile.d/nanabox-gpu.sh 2>/dev/null | grep -Eq '^0:[0-7]{1,2}[0145][0145]$' &&
   head -n 1 /etc/profile.d/nanabox-gpu.sh | grep -Fqx '# Managed by NanaBox GuestTool' &&
   awk '$2=="/usr/lib/wsl/lib" {
       count++
       if (($3=="9p" || $3=="overlay") && ("," $4 ",") ~ /,ro,/) found=1
   } END {exit !(count==1 && found)}' /proc/mounts; then
    case ":${PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export PATH="/usr/lib/wsl/lib${PATH:+:$PATH}" ;; esac
    case ":${LD_LIBRARY_PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export LD_LIBRARY_PATH="/usr/lib/wsl/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ;; esac
    case ":${LIBRARY_PATH-}:" in *:/usr/lib/wsl/lib:*) ;; *) export LIBRARY_PATH="/usr/lib/wsl/lib${LIBRARY_PATH:+:$LIBRARY_PATH}" ;; esac
elif [ -f /etc/ld.so.conf.d/90-nanabox-gpu-package.conf ] && [ ! -L /etc/ld.so.conf.d/90-nanabox-gpu-package.conf ]; then
    # Parse bounded directory data. Never source an installed package profile.
    if stat -c '%u:%a' /etc/ld.so.conf.d/90-nanabox-gpu-package.conf 2>/dev/null |
       grep -Eq '^0:[0-7]{1,2}[0145][0145]$'; then
        nanabox_gpu_dirs=$(awk '
            NR==1 {if ($0!="# Managed by NanaBox GPU Deployment v1") exit 1; next}
            NR>513 || length($0)>4096 {exit 1}
            {
                if ($0 !~ /^\/var\/lib\/nanabox-gpu\/packages\/[a-f0-9]+\/linux\/[A-Za-z0-9\/._+@-]+$/ ||
                    $0 ~ /\/\.\.?\/|\/\// || $0 ~ /\/\.\.?$/) exit 1
                split($0, parts, "/")
                if (length(parts[6])!=32 || (id!="" && id!=parts[6])) exit 1
                id=parts[6]; value=value (value=="" ? "" : ":") $0
            }
            END {if (NR<2 || NR>513 || id=="") exit 1; print value}
        ' /etc/ld.so.conf.d/90-nanabox-gpu-package.conf) && {
            case ":${LD_LIBRARY_PATH-}:" in *:"$nanabox_gpu_dirs":*) ;; *) export LD_LIBRARY_PATH="$nanabox_gpu_dirs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ;; esac
            case ":${LIBRARY_PATH-}:" in *:"$nanabox_gpu_dirs":*) ;; *) export LIBRARY_PATH="$nanabox_gpu_dirs${LIBRARY_PATH:+:$LIBRARY_PATH}" ;; esac
            nanabox_gpu_bin=${nanabox_gpu_dirs%%/linux/*}/linux/bin
            if [ -d "$nanabox_gpu_bin" ]; then
                case ":${PATH-}:" in *:"$nanabox_gpu_bin":*) ;; *) export PATH="$nanabox_gpu_bin${PATH:+:$PATH}" ;; esac
            fi
        }
        unset nanabox_gpu_dirs nanabox_gpu_bin
    fi
fi
# END NanaBox GuestTool GPU profile compatibility v3
NANABOX_PROFILE
        ;;
    loader) cat <<'NANABOX_LOADER'
# BEGIN NanaBox GuestTool GPU loader compatibility v1
include /etc/ld.so.conf.d/90-nanabox-gpu*.conf
# END NanaBox GuestTool GPU loader compatibility v1
NANABOX_LOADER
        ;;
    *) return 2 ;;
    esac
}

nanabox_gpu_compat_file() (
    set -eu
    ng_file=$1; ng_kind=$2; ng_enable=$3
    protected /etc
    if [ ! -e "$ng_file" ] && [ ! -L "$ng_file" ]; then
        [ "$ng_enable" = true ] || exit 0
        (set -C; : > "$ng_file")
        chmod 0644 "$ng_file"
    fi
    regular "$ng_file"
    ng_mode=$(stat -c %a "$ng_file"); ng_gid=$(stat -c %g "$ng_file")
    ng_before=$(sha256sum "$ng_file" | awk '{print $1}')
    ng_new=; ng_expected=; ng_existing=; ng_wanted=
    trap 'rm -f -- "$ng_new" "$ng_expected" "$ng_existing" "$ng_wanted"' 0
    ng_new=$(mktemp /etc/.nanabox-gpu-compat.XXXXXXXX)
    ng_expected=$(mktemp /etc/.nanabox-gpu-compat.XXXXXXXX)
    ng_existing=$(mktemp /etc/.nanabox-gpu-compat.XXXXXXXX)
    ng_wanted=$(mktemp /etc/.nanabox-gpu-compat.XXXXXXXX)
    nanabox_gpu_compat_block "$ng_kind" > "$ng_expected"
    cp "$ng_expected" "$ng_wanted"
    if [ "$ng_kind" = profile ]; then
        ng_markers=$(grep -Ec '^# (BEGIN|END) NanaBox GuestTool GPU profile compatibility v' "$ng_file" || :)
        [ "$ng_markers" = 0 ] || [ "$ng_markers" = 2 ] || { echo 'Ambiguous GPU profile compatibility versions; configuration retained.' >&2; exit 1; }
        if grep -Fqx '# BEGIN NanaBox GuestTool GPU profile compatibility v1' "$ng_file"; then
            nanabox_gpu_compat_block profile-v1 > "$ng_expected"
        elif grep -Fqx '# BEGIN NanaBox GuestTool GPU profile compatibility v2' "$ng_file"; then
            nanabox_gpu_compat_block profile-v2 > "$ng_expected"
        elif [ "$ng_markers" != 0 ] && ! grep -Fqx '# BEGIN NanaBox GuestTool GPU profile compatibility v3' "$ng_file"; then
            echo 'Unknown GPU profile compatibility version; configuration retained.' >&2; exit 1
        fi
    fi
    ng_begin=$(head -n 1 "$ng_expected"); ng_end=$(tail -n 1 "$ng_expected")
    ng_begins=$(grep -Fxc "$ng_begin" "$ng_file" || :)
    ng_ends=$(grep -Fxc "$ng_end" "$ng_file" || :)
    if [ "$ng_begins" = 0 ] && [ "$ng_ends" = 0 ]; then
        [ "$ng_enable" = true ] || exit 0
        cat "$ng_file" > "$ng_new"
        printf '\n' >> "$ng_new"
        cat "$ng_wanted" >> "$ng_new"
    else
        [ "$ng_begins" = 1 ] && [ "$ng_ends" = 1 ] || { echo 'Ambiguous GPU compatibility markers; existing configuration retained.' >&2; exit 1; }
        awk -v first="$ng_begin" -v last="$ng_end" '$0==first {copy=1} copy {print} $0==last {copy=0}' "$ng_file" > "$ng_existing"
        cmp -s "$ng_expected" "$ng_existing" || { echo 'An edited GPU compatibility block was retained.' >&2; exit 1; }
        if [ "$ng_enable" = true ] && cmp -s "$ng_expected" "$ng_wanted"; then exit 0; fi
        awk -v first="$ng_begin" -v last="$ng_end" -v enable="$ng_enable" -v replacement="$ng_wanted" '
            $0==first {if(enable=="true") while((getline line < replacement)>0) print line; close(replacement); skip=1;next}
            $0==last {skip=0;next} !skip {print}' "$ng_file" > "$ng_new"
    fi
    chown "0:$ng_gid" "$ng_new"; chmod "$ng_mode" "$ng_new"
    regular "$ng_file"
    [ "$(sha256sum "$ng_file" | awk '{print $1}')" = "$ng_before" ] || { echo 'The system configuration changed during GPU registration.' >&2; exit 1; }
    mv -f "$ng_new" "$ng_file"
)

nanabox_gpu_compat_enable() (
    set -eu
    protected /etc
    for ng_directory in /etc/profile.d /etc/ld.so.conf.d; do
        if [ ! -e "$ng_directory" ] && [ ! -L "$ng_directory" ]; then mkdir -m 0755 "$ng_directory"; fi
        protected "$ng_directory"
        [ -d "$ng_directory" ] || { echo 'GPU environment registration requires a directory.' >&2; exit 1; }
    done
    nanabox_gpu_compat_file /etc/profile profile true
    nanabox_gpu_compat_file /etc/ld.so.conf loader true
)

nanabox_gpu_compat_disable() (
    set -eu
    # The separate offline package owns its environment independently of the
    # service supervisor. Do not break it when disabling live Plan9 services.
    if [ -e /etc/ld.so.conf.d/90-nanabox-gpu-package.conf ] || [ -L /etc/ld.so.conf.d/90-nanabox-gpu-package.conf ]; then
        regular /etc/ld.so.conf.d/90-nanabox-gpu-package.conf
        echo 'Offline GPU environment remains installed; its compatibility hooks were retained.'
        exit 0
    fi
    nanabox_gpu_compat_file /etc/profile profile false
    nanabox_gpu_compat_file /etc/ld.so.conf loader false
)
