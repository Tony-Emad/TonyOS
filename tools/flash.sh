#!/usr/bin/env bash
# Build TonyOS and flash it to the board. If the board is on Wi-Fi it installs
# over the network (the board shows the update screen with progress); otherwise
# over USB (the board shows a "Flashing over USB" notice first, if reachable).
#
#   tools/flash.sh               build, flash, open the serial log (USB only)
#   tools/flash.sh --no-monitor  build and flash only
#   tools/flash.sh --usb         always flash over USB (needed after changing
#                                the partition table or bootloader settings)
#   tools/flash.sh --erase       wipe the whole flash first (settings too, USB)
#   tools/flash.sh --port /dev/cu.usbmodem1101
#
# Board address: TONYOS_HOST (default tonyos.local). Wi-Fi installs need the
# API token: export TONYOS_TOKEN=... (Settings > Network > Web panel). Without
# it the board refuses the upload and this script uses USB.
# Same as `make flash`. Needs PlatformIO: pip install platformio

set -euo pipefail
cd "$(dirname "$0")/.."

PORT=""
ERASE=0
MONITOR=1
USB_ONLY=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --port) PORT="${2:-}"; shift 2 ;;
        --erase) ERASE=1; shift ;;
        --no-monitor) MONITOR=0; shift ;;
        --usb) USB_ONLY=1; shift ;;
        -h|--help) sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "Unknown option: $1 (try --help)"; exit 1 ;;
    esac
done

say() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
fail() { printf '\033[1;31mError:\033[0m %s\n' "$*" >&2; exit 1; }

# ---- PlatformIO ----
PIO="$(command -v pio || true)"
[[ -z "$PIO" && -x "$HOME/.platformio/penv/bin/pio" ]] && PIO="$HOME/.platformio/penv/bin/pio"
[[ -n "$PIO" ]] || fail "PlatformIO not found. Install it with: pip install platformio"

# ---- Find the board's USB port ----
find_port() {
    # Native USB shows up as usbmodem*, a CH340 / CP210x USB-serial chip as usbserial* / wchusbserial*
    if [[ -z "$PORT" ]]; then
        ports=()
        for p in /dev/cu.usbmodem* /dev/cu.usbserial* /dev/cu.wchusbserial* /dev/ttyACM* /dev/ttyUSB*; do
            [[ -e "$p" ]] && ports+=("$p")
        done
        if [[ ${#ports[@]} -eq 0 ]]; then
            fail "No board found. Plug it in with a USB data cable (not a charge-only one) and try again."
        elif [[ ${#ports[@]} -eq 1 ]]; then
            PORT="${ports[0]}"
        else
            echo "More than one USB device found:"
            for i in "${!ports[@]}"; do echo "  $((i + 1))) ${ports[$i]}"; done
            read -rp "Which one is the board? [1-${#ports[@]}] " pick
            [[ "$pick" =~ ^[0-9]+$ && "$pick" -ge 1 && "$pick" -le ${#ports[@]} ]] || fail "No port chosen."
            PORT="${ports[$((pick - 1))]}"
        fi
    fi
}

# ---- The running board over Wi-Fi (for the screen notice and Wi-Fi installs) ----
HOST="${TONYOS_HOST:-tonyos.local}"
AUTH=()
[[ -n "${TONYOS_TOKEN:-}" ]] && AUTH=(-H "Authorization: Bearer $TONYOS_TOKEN")
# Resolve .local once: curl's own mDNS lookups can stall for seconds
if [[ "$HOST" == *.local ]]; then
    # `|| true`: a timed-out ping fails the pipeline, and set -e would end the script silently
    ip="$(ping -c1 -t2 "$HOST" 2>/dev/null | sed -n 's/^PING [^(]*(\([0-9.]*\)).*/\1/p' || true)"
    [[ -n "$ip" ]] && HOST="$ip"
fi
board_online() { [[ "$(curl -s -m 3 -o /dev/null -w '%{http_code}' ${AUTH[@]+"${AUTH[@]}"} "http://$HOST/api/status")" == 200 ]]; }
board_cmd() { curl -s -m 3 -o /dev/null ${AUTH[@]+"${AUTH[@]}"} -H "Content-Type: application/json" -d "$1" "http://$HOST/api/command" || true; }

# ---- Build ----
say "Building..."
"$PIO" run -e board

# ---- Over Wi-Fi: the board checks and installs it like a web panel upload ----
# The plain .bin: the board writes the upload to flash as it arrives (boards before 0.1.8
# refuse a .gz; newer ones unpack it on the fly)
bin=".pio/build/board/firmware.bin"
ONLINE=0
[[ $USB_ONLY -eq 0 && -z "${TONYOS_TOKEN:-}" ]] && say "TONYOS_TOKEN not set: Wi-Fi install skipped (Settings > Network > Web panel shows the token)"
[[ $USB_ONLY -eq 0 && $ERASE -eq 0 && -z "$PORT" ]] && board_online && ONLINE=1
if [[ $ONLINE -eq 1 && -f "$bin" ]]; then
    say "Board online at $HOST: installing over Wi-Fi (progress on its screen)..."
    board_cmd '{"cmd":"flashing","via":"wifi"}'
    if curl --fail-with-body -sS -m 300 ${AUTH[@]+"${AUTH[@]}"} -H "Content-Type: application/octet-stream" \
        --data-binary @"$bin" "http://$HOST/api/update"; then
        echo
        say "Done. The board installs the update and restarts into it."
        exit 0
    fi
    echo
    say "Wi-Fi install failed; trying USB."
fi

[[ -n "$PORT" ]] || find_port
say "Board on $PORT"

# ---- Optional full erase ----
if [[ $ERASE -eq 1 ]]; then
    read -rp "Erase ALL flash on the board (settings, saved Wi-Fi, PIN, files)? [y/N] " ok
    [[ "$ok" == "y" || "$ok" == "Y" ]] || fail "Cancelled."
    say "Erasing flash..."
    "$PIO" run -e board -t erase --upload-port "$PORT"
fi

# ---- Flash: bootloader + partition table + OTA data + app (esptool compresses them) ----
# Not `-t nobuild`: that uploads only the app, at the wrong address for our partition table
say "Flashing..."
if [[ $ONLINE -eq 1 ]] || board_online; then
    board_cmd '{"cmd":"flashing","via":"usb"}'  # notice on the screen until the chip resets
    sleep 1
fi
if ! "$PIO" run -e board -t upload --upload-port "$PORT"; then
    cat >&2 <<'EOF'

Flashing failed. Put the board in download mode and run this again:
  1. Hold the BOOT button
  2. Press and release RESET
  3. Release BOOT
Still failing? Try another USB cable or port, or close any open serial monitor.
EOF
    exit 1
fi

say "Done. The board restarts into TonyOS."
[[ -f "$bin" ]] && echo "    For updates from the SD card: copy $bin to TonyOS/update/tonyos.bin (or $bin.gz to tonyos.bin.gz)"

# ---- Boot log ----
# Only in a real terminal: `pio device monitor` refuses piped / scripted stdin
# (editors, CI, agents) and would fail a flash that already worked
if [[ $MONITOR -eq 1 && ! -t 0 ]]; then
    say "No interactive terminal: boot log skipped (run 'make monitor' to see it)"
elif [[ $MONITOR -eq 1 ]]; then
    say "Boot log (Ctrl+C to quit)"
    "$PIO" device monitor -e board --port "$PORT"
fi
