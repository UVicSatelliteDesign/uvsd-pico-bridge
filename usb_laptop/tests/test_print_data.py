"""Smoke-test the USB laptop receiver against the raw binary stream the Pico
forwards (spi_connection.c: send_frame_usb sends packets unchanged).

Run from usb_laptop/:
    uv run python tests/test_print_data.py
"""

import os
import pty
import subprocess
import sys
import threading
import time
import tty
from pathlib import Path

# A valid framed packet: AA 55 | TYPE | LEN(4 LE) | PAYLOAD | CRC(2 LE)
# TYPE=0x02, LEN=1, PAYLOAD=0x07, CRC16-CCITT(init=0xFFFF, poly=0x1021) over TYPE+LEN+PAYLOAD.
SAMPLE_PACKET = bytes.fromhex("aa 55 02 01 00 00 00 07 e6 5f")


def pico_stream(fd: int, payload: bytes, repeats: int = 3) -> None:
    time.sleep(0.2)
    for _ in range(repeats):
        os.write(fd, payload)
        time.sleep(0.05)


def main() -> int:
    if not hasattr(pty, "openpty"):
        print("needs a POSIX pseudo-terminal", file=sys.stderr)
        return 1

    pico, laptop = pty.openpty()
    tty.setraw(pico)
    tty.setraw(laptop)
    port = os.ttyname(laptop)

    sender = threading.Thread(
        target=pico_stream, args=(pico, SAMPLE_PACKET), daemon=True
    )
    sender.start()

    # Run the receiver as a subprocess so the infinite read loop can be killed.
    usb_laptop_dir = Path(__file__).resolve().parents[1]
    proc = subprocess.Popen(
        [sys.executable, "-m", "usb_laptop.main", port],
        cwd=usb_laptop_dir,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )

    try:
        time.sleep(1.0)  # allow connect + a few reads
    finally:
        proc.terminate()
        try:
            stdout, stderr = proc.communicate(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()
            stdout, stderr = proc.communicate(timeout=3)

    sender.join(1)
    os.close(pico)
    os.close(laptop)

    expected_hex = SAMPLE_PACKET.hex(" ")
    ok = expected_hex in stdout

    print("=== receiver stdout ===")
    print(stdout)
    if stderr.strip():
        print("=== receiver stderr ===")
        print(stderr)

    if ok:
        print("PASS: received packet bytes were printed as hex")
        return 0

    print("FAIL: expected hex bytes not found in receiver output")
    print(f"expected to find: {expected_hex}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())