#!/usr/bin/env python3
"""Laptop side of the Switch USB-C log channel (libnx usbComms, VID 057E PID 3000, vendor interface 0).

    python3 -I tools/nxusb_log.py [--out nx.log] [--bench bench.csv] [--wait]

Needs: `brew install libusb` and `python3 -m pip install pyusb`. No driver, no sudo on macOS. Start it BEFORE or after
the title (the Switch keeps up to 256 KiB of log in RAM until a reader is attached). Prints every line live, saves the
raw stream to --out, and also writes the benchmark rows ("nxperf: <csv row>") to --bench as a CSV. Ctrl-C stops.
Lines "[usb] dropped N lines" mean the Switch overran its 256 KiB queue while nothing was reading.
"""
import argparse
import sys
import time

VID, PID = 0x057E, 0x3000
BENCH_PREFIX = "nxperf: "
BENCH_HEADER = "tag,swap_end,frames,wall_ms_f,guest_ms_f,present_ms_f,draw_ms_f,minstr_f,dispatch_k_f,fallback_f,fp"


class LineSplitter:
    """Chunks arrive at arbitrary byte boundaries; yield whole decoded lines."""

    def __init__(self):
        self.buf = b""

    def feed(self, data):
        self.buf += data
        *lines, self.buf = self.buf.split(b"\n")
        return [ln.decode("utf-8", "replace").rstrip("\r") for ln in lines]


def bench_row(line):
    """The CSV row of a '<time prefix?>nxperf: tag,swap,...' log line, else None. 11 comma separated fields."""
    i = line.find(BENCH_PREFIX)
    if i < 0:
        return None
    row = line[i + len(BENCH_PREFIX):].strip()
    return row if row.count(",") == BENCH_HEADER.count(",") else None


def find_device(usb_core):
    return usb_core.find(idVendor=VID, idProduct=PID)


def run(args):
    import usb.core, usb.util  # pyusb, imported late so the helpers above are testable without it
    out = open(args.out, "ab") if args.out else None
    bench = None
    if args.bench:
        bench = open(args.bench, "a")
        bench.write(BENCH_HEADER + "\n")
    while True:
        dev = find_device(usb.core)
        if dev is None:
            if not args.wait:
                print("no Switch on USB (VID 057E PID 3000): start the title with NWIIU_NX_USBLOG=1, cable in, then retry"
                      " (or use --wait)", file=sys.stderr)
                return 1
            time.sleep(1)
            continue
        dev.set_configuration()
        cfg = dev.get_active_configuration()
        intf = cfg[(0, 0)]
        ep_in = usb.util.find_descriptor(intf, custom_match=lambda e: usb.util.endpoint_direction(e.bEndpointAddress) == usb.util.ENDPOINT_IN)
        print(f"connected: {dev.manufacturer if hasattr(dev, 'manufacturer') else 'Switch'}, endpoint 0x{ep_in.bEndpointAddress:02x}", file=sys.stderr)
        splitter = LineSplitter()
        try:
            while True:
                try:
                    data = bytes(ep_in.read(65536, timeout=2000))
                except usb.core.USBTimeoutError:
                    continue
                if out:
                    out.write(data); out.flush()
                for line in splitter.feed(data):
                    print(line, flush=True)
                    row = bench_row(line)
                    if row and bench:
                        bench.write(row + "\n"); bench.flush()
        except usb.core.USBError as e:
            print(f"USB closed ({e}); the title ended or the cable was pulled", file=sys.stderr)
            if not args.wait:
                return 0
        except KeyboardInterrupt:
            return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", help="raw log file (appended)")
    ap.add_argument("--bench", help="CSV file for the benchmark rows")
    ap.add_argument("--wait", action="store_true", help="keep waiting / reconnecting")
    return run(ap.parse_args(argv))


if __name__ == "__main__":
    sys.exit(main())
