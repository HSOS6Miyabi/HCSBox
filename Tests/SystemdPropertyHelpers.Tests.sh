#!/bin/sh
set -eu

repository=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
temporary=$(mktemp -d)
trap 'rm -rf -- "$temporary"' EXIT HUP INT TERM
mock_bin=$temporary/bin
mkdir -p "$mock_bin"
export SYSTEMCTL_MOCK_LOG=$temporary/systemctl.log
export SYSTEMCTL_MOCK_MODE=success
export SYSTEMCTL_MOCK_VALUE=/etc/systemd/system/fixture.service
cat >"$mock_bin/systemctl" <<'MOCK'
#!/bin/sh
printf '%s\n' "$*" >>"$SYSTEMCTL_MOCK_LOG"
for argument do
    case "$argument" in --value) echo 'unsupported option: --value' >&2; exit 1 ;; esac
done
[ "$#" -eq 3 ] && [ "$1" = show ] || exit 64
case "$2" in
    --property=FragmentPath) property=FragmentPath ;;
    --property=DropInPaths) property=DropInPaths ;;
    *) exit 64 ;;
esac
[ "$3" = fixture.service ] || exit 64
case "$SYSTEMCTL_MOCK_MODE" in
    success) printf '%s=%s\n' "$property" "$SYSTEMCTL_MOCK_VALUE" ;;
    empty) printf '%s=\n' "$property" ;;
    no-output) : ;;
    nonzero) printf '%s=stale-value\n' "$property"; exit 7 ;;
    other-key) printf 'UnexpectedKey=stale-value\n' ;;
    duplicate) printf '%s=first\n%s=second\n' "$property" "$property" ;;
    multiline) printf '%s=first\nUnexpectedKey=second\n' "$property" ;;
    *) exit 64 ;;
esac
MOCK
chmod +x "$mock_bin/systemctl"
PATH=$mock_bin:$PATH
export PATH

fail() { echo "FAIL: $*" >&2; exit 1; }
checks=0
failures=0
expect_success() {
    property=$1
    expected=$2
    mode=$3
    SYSTEMCTL_MOCK_MODE=$mode
    SYSTEMCTL_MOCK_VALUE=$expected
    export SYSTEMCTL_MOCK_MODE SYSTEMCTL_MOCK_VALUE
    : >"$SYSTEMCTL_MOCK_LOG"
    if actual=$(systemd_property "$property" fixture.service); then :; else fail "$property/$mode unexpectedly failed"; fi
    [ "$actual" = "$expected" ] || fail "$property/$mode returned <$actual>, expected <$expected>"
    if grep -q -- '--value' "$SYSTEMCTL_MOCK_LOG"; then fail "$property used unsupported --value"; fi
    checks=$((checks + 1))
}
expect_failure() {
    property=$1
    mode=$2
    SYSTEMCTL_MOCK_MODE=$mode
    SYSTEMCTL_MOCK_VALUE=stale-value
    export SYSTEMCTL_MOCK_MODE SYSTEMCTL_MOCK_VALUE
    : >"$SYSTEMCTL_MOCK_LOG"
    if actual=$(systemd_property "$property" fixture.service); then
        echo "FAIL: $property/$mode was accepted as <$actual>" >&2
        failures=$((failures + 1))
    else
        checks=$((checks + 1))
    fi
}
legacy_log=$SYSTEMCTL_MOCK_LOG
: >"$legacy_log"
if systemctl show --property=FragmentPath --value fixture.service >/dev/null 2>&1; then
    fail 'mock systemd 219 unexpectedly accepted --value'
fi

for relative in \
    GuestTool/InstallLinuxGuestPackage.sh \
    GuestTool/UninstallLinuxGuestPackage.sh \
    GuestTool/InstallLinuxGuestFilesystem.sh \
    GuestTool/UninstallLinuxGuest.sh; do
    file=$repository/$relative
    function_source=$(awk '
        /^systemd_property\(\) \($/ { copying=1 }
        copying { print }
        copying && /^\)$/ { found=1; exit }
        END { if (!found) exit 1 }
    ' "$file") || fail "cannot extract systemd_property from $relative"
    eval "$function_source"

    expect_success FragmentPath /etc/systemd/system/fixture.service success
    expect_success FragmentPath '' empty
    expect_failure FragmentPath no-output
    expect_failure FragmentPath nonzero
    expect_failure FragmentPath other-key
    expect_failure FragmentPath duplicate
    expect_failure FragmentPath multiline
    expect_failure UnknownProperty success
    if [ "$relative" = GuestTool/InstallLinuxGuestPackage.sh ] ||
       [ "$relative" = GuestTool/UninstallLinuxGuestPackage.sh ]; then
        expect_success DropInPaths '' empty
        expect_failure DropInPaths no-output
        expect_failure DropInPaths nonzero
        expect_failure DropInPaths other-key
        expect_failure DropInPaths duplicate
        expect_failure DropInPaths multiline
    else
        expect_failure DropInPaths success
    fi
done

if [ "$failures" -ne 0 ]; then
    fail "$failures rejection assertion(s) were not satisfied"
fi
printf 'PASS: extracted systemd_property mock checks (%s assertions)\n' "$checks"
