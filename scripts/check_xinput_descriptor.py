#!/usr/bin/env python3
"""Validate the built USB descriptor against the captured Cyclone 2 identity.

Run against a built image:

    python scripts/check_xinput_descriptor.py firmware/build.s3pad

The default s3pad identity is the owner's wired GameSir Cyclone 2:
3537:1053, bcdDevice 0x0352. The physical controller capture established the
80-byte composite configuration below. Public Cyclone/GameSir research provides
the matching 214-byte auxiliary HID report descriptor used by interface 1.
"""
import sys
from pathlib import Path

REFERENCE_DEVICE = bytes.fromhex(
    "120100020000004037355310520300020301"
)

REFERENCE_CONFIG = bytes.fromhex(
    "0902500002010080fa"
    "0904000002ff5d0100"
    "10211001012482140300031302000300"
    "07058203200001"
    "07050203200008"
    "090401000203000000"
    "09211001000122d600"
    "07058403400001"
    "07050403400005"
)

REFERENCE_HID_REPORT = bytes.fromhex(
    "05010906a1018503050719e029e715002501750195088102750895018101"
    "050719002aff00150026ff007508950a8100050819012903250175019503"
    "910295059101c0060c000901a101850219002bffff0000150027ffff0000"
    "751095028100c005010902a10185090901a1000509190129051500250195"
    "057501810295017503810105010930093116018026ff7f7510950281060938"
    "1581257f75089501810695018103c0c006f0ff0940a1010600ff09008510"
    "150026ff00350046ff007508953f810285120921953f8102850f0922953f"
    "9102c0"
)

DESC_CONFIG = 0x02
DESC_INTERFACE = 0x04
DESC_ENDPOINT = 0x05
DESC_HID = 0x21


def fail(message):
    print("FAIL: " + message)
    sys.exit(1)


def one_app_image(build):
    images = [
        path for path in build.glob("*.bin")
        if "bootloader" not in str(path) and "partition" not in str(path)
    ]
    if not images:
        fail("no application .bin in " + str(build))
    return images[0]


def require_once(blob, needle, name):
    at = blob.find(needle)
    if at < 0:
        fail(name + " not found in application image")
    if blob.find(needle, at + 1) >= 0:
        print("WARN: %s appears more than once in the application image" % name)
    return at


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1

    image = one_app_image(Path(sys.argv[1]))
    blob = image.read_bytes()
    print("image: %s (%d B)" % (image.name, len(blob)))

    dev_at = require_once(blob, REFERENCE_DEVICE, "Cyclone 2 device descriptor")
    cfg_at = require_once(blob, REFERENCE_CONFIG, "Cyclone 2 configuration descriptor")
    require_once(blob, REFERENCE_HID_REPORT, "214-byte Cyclone HID report descriptor")

    print("  device descriptor @ 0x%X: 3537:1053 rev 0352, EP0 64 - OK" % dev_at)
    print("  configuration descriptor @ 0x%X: 80 B, 2 interfaces - OK" % cfg_at)
    print("  auxiliary HID report descriptor: 214 B - OK")

    desc = REFERENCE_CONFIG
    total = desc[2] | (desc[3] << 8)
    if total != len(desc):
        fail("reference wTotalLength does not match actual reference bytes")
    if desc[4] != 2:
        fail("reference configuration must expose two interfaces")

    interfaces = []
    endpoints = []
    hid_descriptors = []
    i = 0
    while i < len(desc):
        if i + 2 > len(desc):
            fail("truncated descriptor header")
        blen, btype = desc[i], desc[i + 1]
        if blen == 0 or i + blen > len(desc):
            fail("invalid descriptor length at offset %d" % i)
        block = desc[i:i + blen]
        if btype == DESC_INTERFACE:
            interfaces.append(block)
        elif btype == DESC_ENDPOINT:
            endpoints.append(block)
        elif btype == DESC_HID:
            hid_descriptors.append(block)
        i += blen

    if len(interfaces) != 2:
        fail("expected 2 interfaces, found %d" % len(interfaces))
    if len(endpoints) != 4:
        fail("expected 4 data endpoints, found %d" % len(endpoints))

    if0, if1 = interfaces
    if tuple(if0[5:8]) != (0xFF, 0x5D, 0x01):
        fail("interface 0 is not FF/5D/01 XUSB")
    if tuple(if1[5:8]) != (0x03, 0x00, 0x00):
        fail("interface 1 is not 03/00/00 HID")

    eps = {
        e[2]: (e[4] | (e[5] << 8), e[6])
        for e in endpoints
    }
    expected_eps = {
        0x82: (32, 1),
        0x02: (32, 8),
        0x84: (64, 1),
        0x04: (64, 5),
    }
    if eps != expected_eps:
        fail("endpoint layout differs: %r" % eps)

    if len(hid_descriptors) != 2:
        # Interface 0's vendor-specific 0x21 descriptor and interface 1's HID
        # descriptor share the same descriptor type value.
        fail("expected two 0x21 descriptors, found %d" % len(hid_descriptors))
    if len(hid_descriptors[0]) != 16:
        fail("Cyclone XUSB vendor descriptor must be 16 bytes")
    if len(hid_descriptors[1]) != 9:
        fail("Cyclone HID descriptor must be 9 bytes")
    hid_report_len = hid_descriptors[1][7] | (hid_descriptors[1][8] << 8)
    if hid_report_len != len(REFERENCE_HID_REPORT):
        fail("HID descriptor advertises %d bytes, expected 214" % hid_report_len)

    # The captured unit has no manufacturer string, product index 2 and serial index 3.
    if b"Xbox 360 Controller for Windows\x00" not in blob:
        fail("Cyclone product string missing from application image")
    if b"00006F64096B22E7\x00" not in blob:
        fail("captured Cyclone serial string missing from application image")

    print("  interface 0: FF/5D/01, EP82 32 B/1 ms, EP02 32 B/8 ms - OK")
    print("  interface 1: HID, EP84 64 B/1 ms, EP04 64 B/5 ms - OK")
    print("\nOK: built s3pad image contains the captured Cyclone 2 USB identity.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
