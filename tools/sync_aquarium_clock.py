#!/usr/bin/env python3
"""Send the computer's UTC clock to the aquarium over its USB serial port."""

import argparse
import glob
import time

import serial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="USB serial device, e.g. /dev/cu.usbmodem11201")
    args = parser.parse_args()
    ports = [args.port] if args.port else glob.glob("/dev/cu.usbmodem*")
    if len(ports) != 1:
        parser.error("specify --port when there is not exactly one USB modem")

    port = serial.Serial(baudrate=115200, timeout=0.25)
    port.port = ports[0]
    port.dtr, port.rts = True, False
    try:
        with port:
            deadline = time.monotonic() + 12
            while time.monotonic() < deadline:
                port.write(f"TIME {int(time.time())}\n".encode("ascii"))
                until = time.monotonic() + 1
                while time.monotonic() < until:
                    line = port.readline().strip()
                    if line == b"[fish] TIME OK":
                        print("Aquarium clock synchronized (UTC+08:00 on the screen).")
                        return
                    if line == b"[fish] TIME ERROR":
                        parser.exit(1, "Aquarium rejected the time; check the Mac clock and saved timeline.\n")
    except (OSError, serial.SerialException) as exc:
        parser.exit(1, f"Could not synchronize the aquarium: {exc}\n")
    parser.exit(1, "No reply from the aquarium. Check the port and close any serial monitor.\n")


if __name__ == "__main__":
    main()
