#!/usr/bin/env python3
"""Reproduce P5092 default USB identity locally; never contacts the head unit.

Only ASCII serials are supported: UnicodeString8.length semantics for non-ASCII
input have not been established. Saved collision suffixes are outside this model.
"""
import hashlib
import struct

APPLE_USB_VENDOR_ID = 0x05AC
USB_ID_MAX = 0xFFFF


def default_address(vendor_id, product_id, serial):
    if not 0 <= vendor_id <= USB_ID_MAX or not 0 <= product_id <= USB_ID_MAX:
        raise ValueError('USB ID outside uint16 range')
    if not serial or any(byte == 0 or byte > 0x7f for byte in serial):
        raise ValueError('Only nonempty ASCII serial bytes are verified')
    return hashlib.md5(struct.pack('<HH', vendor_id, product_id) + serial).hexdigest()


def matching_products(serial, expected_address, vendor_id=APPLE_USB_VENDOR_ID):
    if len(expected_address) != 32 or any(c not in '0123456789abcdefABCDEF'
                                          for c in expected_address):
        raise ValueError('Expected address must be a 32-character MD5 hex string')
    expected_address = expected_address.lower()
    return [product for product in range(USB_ID_MAX + 1)
            if default_address(vendor_id, product, serial) == expected_address]
