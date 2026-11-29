#!/bin/bash
# cetus-ui-tests.sh — UI corner-case tests for Cetus iSCSI Target and Initiator.
#
# Drives both apps in macOS guests run by macvm (github.com/roisincrtai/Scriptable-MacVM):
# clicks controls by their on-screen labels (OCR), and checks the results in
# the UI, in the guests' disks and in the apps' processes.  The target app
# runs in $TARGET_VM and the initiator in $INITIATOR_VM, two separate
# machines on macvm's private network; the initiator connects to the target
# VM's address.  (With one VM for both, it connects over 127.0.0.1.)
#
# Setup the tests expect:
#   - the target app installed in $TARGET_VM, the initiator (VHBA driver
#     activated) in $INITIATOR_VM;
#   - the target app serving $TARGET_IQN with CHAP ($CHAP_USER/$CHAP_SECRET,
#     mutual $MUTUAL_USER/$MUTUAL_SECRET) and a LUN 0 backed by storage;
#   - the target's LUNs hold no data you need: setup blanks their partition tables.
#
# Usage: MACVM=/path/to/macvm TARGET_VM=name INITIATOR_VM=name TARGET_IQN=iqn... CHAP_USER=... CHAP_SECRET=... \
#        MUTUAL_USER=... MUTUAL_SECRET=... cetus-ui-tests.sh [--only SUBSTRING]
# SHOTS=DIR saves a screenshot of every failure there.
set -u

MACVM=${MACVM:-macvm}
TARGET_VM=${TARGET_VM:-${VM:?set TARGET_VM and INITIATOR_VM (or VM for one guest)}}
INITIATOR_VM=${INITIATOR_VM:-$TARGET_VM}
if [ "$TARGET_VM" = "$INITIATOR_VM" ]; then PORTAL_HOST=${PORTAL_HOST:-127.0.0.1}
else PORTAL_HOST=${PORTAL_HOST:-$("$MACVM" ip "$TARGET_VM")}; fi
[ -n "$PORTAL_HOST" ] || { echo "no address for $TARGET_VM"; exit 2; }
CUR=$INITIATOR_VM           # the guest the UI steps act on (set by front)
GUEST_USER=${GUEST_USER:-macvm}
TARGET_IQN=${TARGET_IQN:?set TARGET_IQN}
CHAP_USER=${CHAP_USER:?}; CHAP_SECRET=${CHAP_SECRET:?}
MUTUAL_USER=${MUTUAL_USER:-}; MUTUAL_SECRET=${MUTUAL_SECRET:-}
CONFORMANCE=${CONFORMANCE:-/private/tmp/scsi-conformance}   # scsi-conformance inside the guest
ONLY=""
[ "${1:-}" = "--only" ] && ONLY=${2:-}

TARGET_APP="Cetus iSCSI Target"
INITIATOR_APP="Cetus iSCSI Initiator"
PASS=0; FAIL=0; FAILED=()

# ---------------------------------------------------------------- helpers

steps()  { timeout 180 "$MACVM" do "$CUR" -- "$1" >/dev/null 2>&1; }
screen() { timeout 60 "$MACVM" ocr "$CUR" 2>/dev/null | sed 's/^ *\[[0-9,]*\] //'; }
shows()  { screen | grep -qiF -- "$1"; }
# shows_within TEXT SECONDS: the UI updates a moment after input; look again.
shows_within() { local i; for i in $(seq "${2:-4}"); do shows "$1" && return 0; sleep 1; done; return 1; }
# guest/asuser: the initiator's machine (disks, logs, I/O); tguest/tuser: the target's.
guest()  { timeout "${2:-60}" "$MACVM" exec "$INITIATOR_VM" -- sh -c "$1" 2>/dev/null; }
asuser() { timeout "${2:-60}" "$MACVM" exec "$INITIATOR_VM" --user "$GUEST_USER" -- sh -c "$1" 2>/dev/null; }
tuser()  { timeout "${2:-60}" "$MACVM" exec "$TARGET_VM" --user "$GUEST_USER" -- sh -c "$1" 2>/dev/null; }
vm_of()  { [ "$1" = "$TARGET_APP" ] && echo "$TARGET_VM" || echo "$INITIATOR_VM"; }
# Notification banners pile up over the right of the screen; clear them.
# Clicking a banner dismisses it for good (restarting NotificationCenter
# would only show the pending ones again).
clear_banners() {
    local i p
    for i in 1 2 3 4 5; do
        p=$(timeout 60 "$MACVM" ocr "$INITIATOR_VM" 2>/dev/null | grep -F "Not Ejected" | head -1 | sed -E 's/^ *\[([0-9]+),([0-9]+)\].*/\1 \2/')
        [ -n "$p" ] || return 0
        # Hovering shows the banner's close button at its top-left corner.
        timeout 60 "$MACVM" do "$INITIATOR_VM" -- "move ${p% *} ${p#* }; wait 0.6; click $(( ${p% *} - 248 )) $(( ${p#* } - 27 )); wait 0.8" >/dev/null 2>&1
    done
}
front()  { clear_banners; CUR=$(vm_of "$1")
           timeout 60 "$MACVM" exec "$CUR" --user "$GUEST_USER" -- sh -c "open -a '$1'" >/dev/null 2>&1
           sleep 1.5; steps 'click? "Ignore" 0.5; key escape; wait 0.3; key escape; wait 0.3'; }
# pos LABEL -> "x y" of the label's centre on screen (OCR).
pos()    { timeout 60 "$MACVM" ocr "$CUR" 2>/dev/null | grep -F -- "$1" | head -1 | sed -E 's/^ *\[([0-9]+),([0-9]+)\].*/\1 \2/'; }
# at LABEL DX DY "STEPS": clicks DX,DY away from the label (a field next to
# or under it), then runs STEPS.
at()     { local p; p=$(pos "$1"); [ -n "$p" ] || return 1; steps "click $(( ${p% *} + $2 )) $(( ${p#* } + $3 )); $4"; }
# tree LABEL "STEPS": clicks LABEL in the sidebar (left 600 px) only.
tree()   { local p; p=$(timeout 60 "$MACVM" ocr "$CUR" 2>/dev/null | grep -F -- "$1" |
                        sed -E 's/^ *\[([0-9]+),([0-9]+)\].*/\1 \2/' | awk '$1 < 600' | head -1)
           [ -n "$p" ] || return 1; steps "click ${p% *} ${p#* }; ${2:-wait 1}"; }
# click_last LABEL: clicks the lowest match on screen (a dialog's button
# rather than a toolbar button of the same name).
click_last() { local p; p=$(timeout 60 "$MACVM" ocr "$CUR" 2>/dev/null | grep -F -- "$1" |
                   sed -E 's/^ *\[([0-9]+),([0-9]+)\].*/\2 \1/' | sort -n | tail -1)
               [ -n "$p" ] || return 1; steps "click ${p#* } ${p% *}; ${2:-wait 1}"; }
DEL40=$(for i in $(seq 40); do printf 'key delete; '; done)
alive()  { timeout 60 "$MACVM" exec "$(vm_of "$1")" -- sh -c "pgrep -fq '/$1.app/Contents/MacOS/'" 2>/dev/null; }
disks()  { guest "diskutil list external physical | grep -c '^/dev/disk'" | tr -d ' '; }
ilog()   { guest "cat /private/tmp/cetus-ui-initiator.log 2>/dev/null"; }
# Waits up to $2 seconds for a guest shell condition.
until_() { local i; for i in $(seq "${2:-20}"); do guest "$1" >/dev/null && return 0; sleep 1; done; return 1; }

# Restarts the initiator with its log captured to a file the tests can read.
restart_initiator() {
    asuser "osascript -e 'tell application \"$INITIATOR_APP\" to quit'" >/dev/null; sleep 2
    guest "pkill -f '/$INITIATOR_APP.app/Contents/MacOS/' ; true"; sleep 1
    asuser "('/Applications/$INITIATOR_APP.app/Contents/MacOS/$INITIATOR_APP' > /private/tmp/cetus-ui-initiator.log 2>&1 < /dev/null &)"
    sleep 4
}
# Dismisses "disk not readable" and similar system alerts.
dismiss_alerts() { steps 'click? "Ignore" 1; click? "Ignore" 1; click? "Ignore" 1'; }
unmount_all() { guest 'for d in $(diskutil list external physical | awk "/^\/dev\/disk/{print \$1}"); do diskutil unmountDisk force $d >/dev/null 2>&1; done; true'; }

# Shows the target under its portal (clicks the disclosure arrow,
# which sits left of the label, only when the target is not visible).
expand_portal() {
    timeout 60 "$MACVM" ocr "$INITIATOR_VM" 2>/dev/null | grep -F -- "${TARGET_IQN:0:24}" |
        sed -E 's/^ *\[([0-9]+),.*/\1/' | awk '$1 < 600 {f=1} END {exit !f}' && return 0
    # The disclosure arrow sits in the tree's first indent column (x 80),
    # wherever the label's centre falls for this address.
    local p; p=$(pos "$PORTAL_HOST:3260"); [ -n "$p" ] || return 1
    steps "click 80 ${p#* }; wait 1"
}
# Logged in and macOS has attached the LUNs (waits up to 20 s for them).
connected() {
    ilog | grep -q "LoginInProgress -> LoggedIn" || return 1
    until_ "[ \$(diskutil list external physical | grep -c '^/dev/disk') -gt 0 ]" 20
}
connect_target() {
    front "$INITIATOR_APP"
    expand_portal
    tree "${TARGET_IQN:0:24}" 'wait 1; click "Connect"; wait 6; settle 3'
    dismiss_alerts
}
disconnect_target() {
    unmount_all
    front "$INITIATOR_APP"
    local i
    for i in 1 2 3; do
        steps 'click "Disconnect"; wait 4; settle 2'
        until_ "[ \$(diskutil list external physical | grep -c '^/dev/disk') -eq 0 ]" 10 && return 0
        tree "${TARGET_IQN:0:24}" 'wait 1'          # select the session, try again
    done
    return 1
}

check() {   # check NAME COMMAND...
    local name=$1; shift
    if [ -n "$ONLY" ] && [[ "$name" != *"$ONLY"* ]]; then return; fi
    local t0=$SECONDS out
    clear_banners
    out=$("$@" 2>&1); local rc=$?
    if [ $rc -eq 0 ]; then PASS=$((PASS+1)); printf 'PASS  %-46s %4ds  %s\n' "$name" $((SECONDS-t0)) "$out"
    else FAIL=$((FAIL+1)); FAILED+=("$name: $out"); printf 'FAIL  %-46s %4ds  %s\n' "$name" $((SECONDS-t0)) "$out"
         [ -n "${SHOTS:-}" ] && mkdir -p "$SHOTS" && "$MACVM" screenshot "$CUR" -o "$SHOTS/$name.png" >/dev/null 2>&1; fi
    alive "$TARGET_APP" || { echo "      the target app is not running; relaunching"; tuser "open -a '$TARGET_APP'"; sleep 5; }
    alive "$INITIATOR_APP" || { echo "      the initiator app is not running; relaunching"; restart_initiator; }
}

# ---------------------------------------------------------------- target app cases

t_delete_mapped_storage() {
    front "$TARGET_APP"
    steps 'click "Storage"; wait 1'
    local disk; disk=$(screen | grep -oE 'disk_[0-9]+' | head -1)
    [ -n "$disk" ] || { echo "no storage listed"; return 1; }
    steps "click \"$disk\"; wait 1; click \"Delete Storage\"; wait 1.5"
    shows "$disk" || { echo "storage $disk mapped to a LUN was deleted"; return 1; }
    echo "$disk kept (mapped to a LUN)"
}

t_create_storage_bad_size() {
    front "$TARGET_APP"
    steps 'click "Add Storage"; wait 2'
    shows "Create Storage" || { echo "Create Storage sheet did not open"; return 1; }
    local before; before=$(screen | grep -cE 'disk_[0-9]+')
    # Size field: select it and type 0, then try OK.
    at "Size:" 140 0 "key cmd+a; type 0; key tab; wait 0.5"
    local msg=0; shows_within "greater than zero" 4 && msg=1
    steps 'click? "OK" 1; wait 1.5'
    local still=0; shows "Create Storage" && still=1
    steps 'key escape; wait 0.5; key escape; wait 1'
    local after; after=$(screen | grep -cE 'disk_[0-9]+')
    if [ $still -eq 0 ] && [ "$after" -gt "$before" ]; then echo "a 0-byte storage was created"; return 1; fi
    [ $msg -eq 1 ] || { echo "no message for a 0 size"; return 1; }
    echo "0-byte size refused with a message"
}

t_duplicate_lun() {
    front "$TARGET_APP"
    tree "${TARGET_IQN:0:24}" 'wait 1; click "Add LUN"; wait 2'
    shows "LUN Configuration" || { echo "Add LUN sheet did not open"; return 1; }
    at "LUN ID" 110 0 "key cmd+a; type 0; key tab; wait 0.5"
    local msg=0; shows_within "already in use" 4 && msg=1
    steps 'click "Add LUN" 2; wait 2'
    local open=0; shows "LUN Configuration" && open=1
    local err=0; screen | grep -qiE "already|in use|exists" && err=1
    steps 'key escape; wait 0.5; key escape; wait 1'
    [ $open -eq 1 ] || [ $err -eq 1 ] || { echo "a second LUN 0 was accepted"; return 1; }
    [ $msg -eq 1 ] || { echo "no message for a duplicate LUN ID"; return 1; }
    echo "duplicate LUN ID refused with a message"
}

t_portal_restart_with_session() {
    connected || connect_target
    connected || { echo "could not connect first"; return 1; }
    guest ': > /private/tmp/mark' ; local n0; n0=$(ilog | grep -c "Session recovered")
    front "$TARGET_APP"
    steps 'click "Stop Portal"; wait 4; click "Start Portal"; wait 2'
    until_ "[ \$(grep -c 'Session recovered' /private/tmp/cetus-ui-initiator.log) -gt $n0 ]" 40 ||
        { echo "initiator did not recover after the portal restart"; return 1; }
    [ "$(disks)" -gt 0 ] || { echo "disks gone after recovery"; return 1; }
    echo "session recovered, disks kept"
}

# Logs in from the command line (scsi-conformance in the guest), independent
# of the initiator app: prints "ok" or "refused".
# cli_expect SECRET ok|refused: retries for a few seconds (the app applies
# edits shortly after the last keystroke).
cli_expect() { local i r; for i in 1 2 3 4 5 6; do r=$(cli_login "$1"); [ "$r" = "$2" ] && { echo "$r"; return 0; }; sleep 1; done; echo "$r"; }
cli_login() {   # cli_login SECRET
    local mutual=""; [ -n "$MUTUAL_USER" ] && mutual="--mutual $MUTUAL_USER:$MUTUAL_SECRET"
    guest "$CONFORMANCE --portal $PORTAL_HOST:3260 --target $TARGET_IQN --chap $CHAP_USER:$1 $mutual --only spc.test-unit-ready 2>&1 | grep -q ' passed' && echo ok || echo refused"
}

t_live_chap_change() {
    guest "test -x $CONFORMANCE" || { echo "needs scsi-conformance in the guest at $CONFORMANCE"; return 1; }
    connected || connect_target
    front "$TARGET_APP"
    tree "${TARGET_IQN:0:24}" "wait 1; move 1260 500; scroll -300; wait 0.5; scroll -300; wait 0.5; scroll -300; wait 1"
    shows "Secret:" || { echo "CHAP fields not found"; return 1; }
    shows "$CHAP_USER" || { echo "saved CHAP username not shown (fields blank after relaunch)"; return 1; }
    at "Secret:" 560 50 "key cmd+a; key delete; type changedsecret99; key tab; wait 2"
    local old new kept=1
    old=$(cli_expect "$CHAP_SECRET" refused); new=$(cli_expect changedsecret99 ok)
    [ "$(disks)" -gt 0 ] || kept=0
    at "Secret:" 560 50 "key cmd+a; key delete; type $CHAP_SECRET; key tab; wait 2"
    local restored; restored=$(cli_expect "$CHAP_SECRET" ok)
    [ "$old" = refused ] || { echo "old secret still accepted after the change"; return 1; }
    [ "$new" = ok ] || { echo "new secret not accepted"; return 1; }
    [ $kept -eq 1 ] || { echo "the live session dropped on a CHAP change"; return 1; }
    [ "$restored" = ok ] || { echo "restoring the secret did not take effect"; return 1; }
    echo "applies to new logins at once; live session kept"
}

# ---------------------------------------------------------------- initiator app cases

open_discover() { front "$INITIATOR_APP"; steps 'click "Discover"; wait 2'; shows "Portal Address"; }

t_discover_invalid_host() {
    open_discover || { echo "Discover dialog did not open"; return 1; }
    at "Host:" 420 0 "key cmd+a; type not-an-address; wait 1"
    local warned=0; shows_within "valid IPv4" 4 && warned=1
    steps 'key return; wait 1.5'
    local still=0; shows "Portal Address" && still=1
    steps 'click? "Cancel" 1; wait 1'
    [ $warned -eq 1 ] && [ $still -eq 1 ] || { echo "invalid host not refused (warned=$warned open=$still)"; return 1; }
    echo "invalid address refused with a message"
}

t_discover_unreachable() {
    open_discover || { echo "Discover dialog did not open"; return 1; }
    at "Host:" 420 0 "key cmd+a; type 10.255.255.1; wait 0.5"
    chap_off
    local t0=$SECONDS
    click_last "Discover" 'wait 1'
    local i; for i in $(seq 40); do shows "Discovery failed" && break; sleep 1; done
    local took=$((SECONDS-t0))
    shows "Discovery failed" || { echo "no failure shown after ${took}s"; return 1; }
    steps 'click "Discover"; wait 1.5'
    shows "Portal Address" || { echo "UI not responsive after the failure"; return 1; }
    steps 'click? "Cancel" 1; wait 1'
    echo "failure shown after ${took}s, UI responsive"
}

t_rapid_connect_disconnect() {
    unmount_all
    front "$INITIATOR_APP"
    expand_portal
    local i
    for i in 1 2 3 4 5; do
        tree "${TARGET_IQN:0:24}" 'click "Connect"; wait 0.3; click "Disconnect"; wait 0.3'
    done
    sleep 8; dismiss_alerts; unmount_all
    alive "$INITIATOR_APP" || { echo "initiator crashed"; return 1; }
    connect_target
    connected || { echo "could not connect after rapid toggling"; return 1; }
    echo "app stable, final connect works"
}

t_disconnect_during_io() {
    connected || connect_target
    local d; d=$(guest "diskutil list external physical | awk '/^\/dev\/disk/{print \$1; exit}'")
    [ -n "$d" ] || { echo "no disk"; return 1; }
    unmount_all
    guest "(dd if=/dev/zero of=${d/disk/rdisk} bs=1m count=100000 > /private/tmp/dd.out 2>&1 &) ; true"
    sleep 3
    front "$INITIATOR_APP"
    steps 'click "Disconnect"; wait 6'
    until_ "! pgrep -x dd" 30 || { guest "pkill -x dd"; echo "dd still blocked 30 s after the disconnect"; return 1; }
    alive "$INITIATOR_APP" || { echo "initiator crashed"; return 1; }
    connect_target
    connected || { echo "could not reconnect"; return 1; }
    echo "I/O ended promptly, reconnect works"
}

t_remove_all_while_connected() {
    connected || connect_target
    front "$INITIATOR_APP"
    steps 'click "Remove All Targets"; wait 3'
    dismiss_alerts
    alive "$INITIATOR_APP" || { echo "initiator crashed"; return 1; }
    # Either refused while connected, or the session was logged out cleanly.
    local n; n=$(disks)
    if [ "$n" -gt 0 ] && ! guest "ls /dev/rdisk* >/dev/null"; then echo "inconsistent disks"; return 1; fi
    # Remove All forgets the targets and their saved credentials: restore.
    disconnect_target; rediscover
    echo "app stable ($n disks after Remove All)"
}

t_quit_while_connected() {
    connected || { restart_initiator; rediscover; connect_target; }
    asuser "osascript -e 'tell application \"$INITIATOR_APP\" to quit'" >/dev/null
    until_ "! pgrep -f '/$INITIATOR_APP.app/Contents/MacOS/'" 30 || { echo "app did not quit within 30 s"; return 1; }
    until_ "[ \$(diskutil list external physical | grep -c '^/dev/disk') -eq 0 ]" 20 || { echo "disks left behind after quit"; return 1; }
    restart_initiator
    connect_target
    connected || { echo "could not connect after relaunch"; return 1; }
    echo "clean quit, relaunch reconnects with saved credentials"
}

# CHAP fields in the Discover dialog, located from the "Enable CHAP" toggle
# (placeholders vanish once a field has text).
chap_on()    { shows "Mutual CHAP" || steps 'click "Enable CHAP"; wait 0.8'; }
chap_off()   { shows "Mutual CHAP" && steps 'click "Enable CHAP"; wait 0.8'; true; }
mutual_on()  { shows "Target CHAP" || shows "$MUTUAL_USER" || at "Mutual CHAP" -280 0 "wait 0.8"; }
fill_chap() {   # fill_chap USER SECRET [MUTUAL_USER MUTUAL_SECRET]
    chap_on
    at "Enable CHAP" 230 52  "key cmd+a; type $1"
    at "Enable CHAP" 230 110 "key cmd+a; key delete; type $2"
    if [ -n "${3:-}" ]; then
        mutual_on
        at "Enable CHAP" 230 214 "key cmd+a; type $3"
        at "Enable CHAP" 230 270 "key cmd+a; key delete; type $4"
    fi
}
rediscover() {
    open_discover || return 1
    at "Host:" 420 0 "key cmd+a; type $PORTAL_HOST; wait 0.3"
    fill_chap "$CHAP_USER" "$CHAP_SECRET" "$MUTUAL_USER" "$MUTUAL_SECRET"
    click_last "Discover" 'wait 5; settle 2'
}

# The target's CHAP secret field (scrolls the target's page to it).
target_secret() {   # target_secret SECRET
    front "$TARGET_APP"
    tree "${TARGET_IQN:0:24}" "wait 1; move 1260 500; scroll -300; wait 0.5; scroll -300; wait 0.5; scroll -300; wait 1"
    shows "Secret:" || return 1
    at "Secret:" 560 50 "key cmd+a; key delete; type $1; key tab; wait 2"
}

t_wrong_chap_message() {
    # The initiator's saved secret stops matching: the target now expects
    # another one.  Connecting must say why it failed, not just that it did.
    disconnect_target
    target_secret wrongsecret123 || { echo "target CHAP fields not found"; return 1; }
    local before; before=$(ilog | grep -c "authentication failed")
    connect_target
    # On screen (status bar, protocol log), or the same message on the app's
    # stderr: OCR does not always read the status bar.
    local ok=0
    shows_within "authentication failed" 6 && ok=1
    [ $ok -eq 1 ] || [ "$(ilog | grep -c "authentication failed")" -gt "$before" ] && ok=1
    [ $ok -eq 1 ] || { [ -n "${SHOTS:-}" ] && mkdir -p "$SHOTS" && screen > "$SHOTS/wrong-chap.screen.txt"; }
    target_secret "$CHAP_SECRET" || { echo "could not restore the target's secret"; return 1; }
    [ $ok -eq 1 ] || { echo "no authentication-failed message"; return 1; }
    connect_target
    connected || { echo "could not reconnect with the right credentials"; return 1; }
    echo "clear authentication-failed message"
}

# ---------------------------------------------------------------- run

echo "Cetus UI tests: target app in $TARGET_VM ($PORTAL_HOST), initiator in $INITIATOR_VM, target $TARGET_IQN"
# Start from known credentials: a rebuilt (re-signed) initiator cannot read
# the previous build's keychain item without a password prompt.
asuser "security delete-generic-password -s com.cetuslab.cetusiscsi.initiator.chap >/dev/null 2>&1; true"
restart_initiator
rediscover
# The tests drop sessions on purpose; volumes that auto-mount from the test
# LUNs would then raise "Disk Not Ejected" banners over the toolbar.  Blank
# the LUNs' partition tables (they are test LUNs: --write data only).
connect_target
guest 'for d in $(diskutil list external physical | awk "/^\/dev\/disk/{print \$1}"); do
         diskutil unmountDisk force $d >/dev/null 2>&1; dd if=/dev/zero of=${d/disk/rdisk} bs=1m count=4 2>/dev/null; done; true'
disconnect_target; dismiss_alerts; clear_banners
front "$TARGET_APP"
check target.delete-mapped-storage-blocked    t_delete_mapped_storage
check target.create-storage-zero-size         t_create_storage_bad_size
check target.duplicate-lun-id                 t_duplicate_lun
check initiator.discover-invalid-host         t_discover_invalid_host
check initiator.discover-unreachable-host     t_discover_unreachable
check initiator.wrong-chap-message            t_wrong_chap_message
check target.portal-restart-with-session      t_portal_restart_with_session
check target.live-chap-change                 t_live_chap_change
check initiator.rapid-connect-disconnect      t_rapid_connect_disconnect
check initiator.disconnect-during-io          t_disconnect_during_io
check initiator.remove-all-while-connected    t_remove_all_while_connected
check initiator.quit-while-connected          t_quit_while_connected

echo
echo "$PASS passed, $FAIL failed"
for f in "${FAILED[@]+"${FAILED[@]}"}"; do echo "  FAIL $f"; done
[ $FAIL -eq 0 ]
