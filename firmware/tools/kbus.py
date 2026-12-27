"""Decode IKE broadcasts in MSLink listen-only serial logs or on --port."""

import argparse
from functools import reduce
from operator import xor
import sys


def signed(byte):
    return byte if byte < 128 else byte - 256


def decode(frame):
    # https://github.com/emdzej/xbusx/blob/main/docs/devices/ike.md
    if frame[3] == 0x18:
        speed = "unknown" if frame[4] == 255 else f"{frame[4] * 2} km/h"
        rpm = "unknown" if frame[5] == 255 else f"{frame[5] * 100} rpm"
        return f"speed {speed}, engine {rpm}"
    coolant = signed(frame[5])
    if coolant == 127:
        coolant = 127 + frame[6] if frame[6] < 128 else None
    temp = "unknown" if coolant is None else f"{coolant} C"
    return f"coolant {temp}, ambient {signed(frame[4])} C"


def broadcasts(lines):
    # Scan for exact cluster broadcast headers, even mid-stream. A USB chunk
    # may contain part of a frame, multiple frames or unrelated bus traffic.
    buf = bytearray()
    for line in lines:
        if line.startswith((b"usb:", b"ESP-ROM:", b"kbus: listen only, DS2")):
            buf.clear()
        if not line.startswith(b"kbus: rx "):
            continue
        try:
            buf.extend(bytes.fromhex(line[9:].decode("ascii")))
        except ValueError:
            buf.clear()
            continue
        while len(buf) >= 4:
            if buf[:4] not in (b"\x80\x05\xbf\x18", b"\x80\x06\xbf\x19"):
                del buf[0]
                continue
            size = buf[1] + 2
            if len(buf) < size:
                break
            frame = bytes(buf[:size])
            if reduce(xor, frame):
                del buf[0]
                continue
            del buf[:size]
            yield frame


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="server COM/UART (default: log on stdin)")
    args = parser.parse_args()
    stream = sys.stdin.buffer
    if args.port:
        import serial
        stream = serial.Serial(baudrate=115200, exclusive=True)
        stream.dtr = stream.rts = False
        stream.port = args.port
        stream.open()
    try:
        for frame in broadcasts(iter(stream.readline, b"")):
            print(frame.hex(" ").upper(), decode(frame), flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        if args.port:
            stream.close()


if __name__ == "__main__":
    main()
