#!/usr/bin/env python3
"""Give an aquarium fish a custom USB nickname."""

import argparse
import glob
import time

import serial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fish", type=int, help="fish ID shown in its details")
    parser.add_argument("name", help="up to 8 characters; an empty string clears it")
    parser.add_argument("--port")
    args = parser.parse_args()
    if not 0 < args.fish < 2**32 or len(args.name) > 8 or any(
        not ("a" <= c <= "z" or "A" <= c <= "Z" or "0" <= c <= "9" or c in " -_"
             or "\u4e00" <= c <= "\u9fff") for c in args.name
    ) or args.name != args.name.strip():
        parser.error("use a valid fish ID and up to 8 Chinese or ASCII name characters")
    ports = [args.port] if args.port else glob.glob("/dev/cu.usbmodem*")
    if len(ports) != 1:
        parser.error("specify --port when there is not exactly one USB modem")

    port = serial.Serial(baudrate=115200, timeout=0.25)
    port.port = ports[0]
    port.dtr, port.rts = True, False
    try:
        with port:
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                port.write(f"NAME {args.fish} {args.name}\n".encode("utf-8"))
                until = time.monotonic() + 1
                while time.monotonic() < until:
                    line = port.readline().strip()
                    if line == b"[fish] NAME OK":
                        print(f"Nickname saved for fish #{args.fish}.")
                        return
                    if line == b"[fish] NAME ERROR":
                        parser.exit(1, "Name rejected. Check the fish ID, clock and SD card.\n")
    except (OSError, serial.SerialException) as exc:
        parser.exit(1, f"Could not open the aquarium: {exc}\n")
    parser.exit(1, "No reply from the aquarium. Check the port and close the serial monitor.\n")


if __name__ == "__main__":
    main()
