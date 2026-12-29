#!/usr/bin/env bash
# Build OXSEQ and install it on an OXI ONE (MK1) over USB.
#
#   ./flash.sh           build, wait for bootloader mode, upload
#   ./flash.sh --no-build  upload the existing build/oxseq.bin
#
# Bootloader mode: switch the OXI ONE off, hold MUTE, switch it on. The
# display stays blank and a USB MIDI port "OXI ONE FW Update" appears.
# This works whatever firmware is installed, so a bad build can always be
# replaced. To return to the official firmware, upload its update file with
#   python3 ../sdk/tools/oxi_one_upload.py upload <official>.syx
set -euo pipefail
cd "$(dirname "$0")"

SDK="${OXI_ONE_SDK_DIR:-../sdk}"
UPLOAD="$SDK/tools/oxi_one_upload.py"
BIN=build/oxseq.bin
PORT="OXI ONE FW Update"

if ! python3 -c "import rtmidi" 2>/dev/null; then
    echo "python-rtmidi is missing: pip install -r $SDK/tools/requirements.txt" >&2
    exit 1
fi

if [[ "${1:-}" != "--no-build" ]]; then
    if ! command -v arm-none-eabi-gcc >/dev/null && [[ -z "${ARM_TOOLCHAIN_DIR:-}" ]]; then
        tc=$(ls -d "$(dirname "$PWD")"/toolchain/arm-gnu-toolchain-* 2>/dev/null | head -1 || true)
        [[ -n "$tc" ]] && export ARM_TOOLCHAIN_DIR="$tc"
    fi
    cmake -S . -B build -DCMAKE_BUILD_TYPE=MinSizeRel >/dev/null
    cmake --build build --parallel
fi
[[ -f "$BIN" ]] || { echo "$BIN not found: build first" >&2; exit 1; }

echo
echo "Put the OXI ONE in bootloader mode: switch it off, hold MUTE, switch it on."
echo "Waiting for the \"$PORT\" MIDI port (Ctrl-C to cancel)..."
for _ in $(seq 1 120); do
    if python3 "$UPLOAD" ports 2>/dev/null | grep -q "$PORT"; then
        echo "Found it. Uploading $BIN ($(stat -c %s "$BIN") bytes)..."
        # On Linux the SDK tool can overflow the ALSA sequencer buffer ("seq_midi:
        # MIDI output buffer overrun"); the raw-MIDI uploader doesn't.
        if command -v amidi >/dev/null && [[ "$(uname)" == Linux ]]; then
            python3 -I tools/oxi_flash_raw.py --sdk "$SDK" "$BIN"
        else
            python3 "$UPLOAD" upload "$BIN"
        fi
        echo "Done: the OXI ONE restarts into OXSEQ."
        exit 0
    fi
    sleep 1
done
echo "Gave up after 2 minutes: no \"$PORT\" port. Is the USB cable a data cable?" >&2
exit 1
