#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Append an Android Verified Boot 1.0 SHA256_RSA2048 hash footer to a boot image.

MediaTek MT6855 LK runs avb_slot_verify() against vbmeta_a's CHAIN_PARTITION
descriptor for 'boot' even when the bootloader is unlocked. Without a valid
AVBf footer + AVB0 hash descriptor at the end of the 64 MiB boot_a/boot_b
partition, avb_slot_verify() returns ERROR_INVALID_METADATA and LK halts with:
  ASSERT FAILED at (app/mt_boot/boot_info.c:179): g_boot_info.hdr_loaded

This standalone helper produces a standard AVB 1.0 hash footer using only
Python stdlib and the openssl CLI (zero external Android SDK dependencies).
"""

import argparse
import hashlib
import os
import struct
import subprocess
import sys

AVB_MAGIC = b"AVB0"
AVB_FOOTER_MAGIC = b"AVBf"
AVB_HEADER_SIZE = 256
AVB_FOOTER_SIZE = 64
AVB_ALG_SHA256_RSA2048 = 1
AVB_RSA2048_BITS = 2048
AVB_RSA2048_SIG_SIZE = 256
AVB_SHA256_SIZE = 32
AVB_DESCRIPTOR_TAG_PROPERTY = 0
AVB_DESCRIPTOR_TAG_HASH = 2


def round_up(val: int, align: int) -> int:
    return (val + align - 1) // align * align


def read_rsa2048_modulus(key_path: str) -> int:
    out = subprocess.check_output(
        ["openssl", "rsa", "-in", key_path, "-modulus", "-noout"],
        stderr=subprocess.DEVNULL,
    ).decode("ascii").strip()
    if not out.startswith("Modulus="):
        raise RuntimeError(f"unexpected openssl modulus output: {out!r}")
    mod = int(out.split("=", 1)[1], 16)
    if mod.bit_length() != AVB_RSA2048_BITS:
        raise RuntimeError(f"expected 2048-bit RSA key, got {mod.bit_length()} bits")
    return mod


def encode_avb_rsa2048_pubkey(modulus: int) -> bytes:
    b = 1 << 32
    n0inv = b - pow(modulus, -1, b)
    r = 1 << AVB_RSA2048_BITS
    rrmodn = (r * r) % modulus
    n_bytes = AVB_RSA2048_BITS // 8
    return (
        struct.pack("!II", AVB_RSA2048_BITS, n0inv)
        + modulus.to_bytes(n_bytes, "big")
        + rrmodn.to_bytes(n_bytes, "big")
    )


def build_hash_descriptor(part_name: str, image_size: int, salt: bytes, digest: bytes) -> bytes:
    pn_bytes = part_name.encode("utf-8")
    body = (
        struct.pack(
            "!Q32sLLLL60x",
            image_size,
            b"sha256",
            len(pn_bytes),
            len(salt),
            len(digest),
            0,
        )
        + pn_bytes
        + salt
        + digest
    )
    padded_len = round_up(len(body), 8)
    body += b"\x00" * (padded_len - len(body))
    return struct.pack("!QQ", AVB_DESCRIPTOR_TAG_HASH, len(body)) + body


def build_prop_descriptor(key: str, value: str) -> bytes:
    kb = key.encode("utf-8")
    vb = value.encode("utf-8")
    body = struct.pack("!QQ", len(kb), len(vb)) + kb + b"\x00" + vb + b"\x00"
    padded_len = round_up(len(body), 8)
    body += b"\x00" * (padded_len - len(body))
    return struct.pack("!QQ", AVB_DESCRIPTOR_TAG_PROPERTY, len(body)) + body


def rsa_sign_sha256(key_path: str, payload: bytes) -> bytes:
    # Standard RSASSA-PKCS1-v1_5 SHA-256 signature matching avbtool SHA256_RSA2048
    proc = subprocess.run(
        ["openssl", "dgst", "-sha256", "-sign", key_path],
        input=payload,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=True,
    )
    if len(proc.stdout) != AVB_RSA2048_SIG_SIZE:
        raise RuntimeError(f"unexpected signature length: {len(proc.stdout)}")
    return proc.stdout


def main() -> int:
    ap = argparse.ArgumentParser(description="Append AVB 1.0 SHA256_RSA2048 hash footer.")
    ap.add_argument("--image", required=True, help="Boot image file to update in-place")
    ap.add_argument("--partition-name", default="boot", help="AVB partition name (default: boot)")
    ap.add_argument("--partition-size", type=int, required=True, help="Exact partition size in bytes")
    ap.add_argument("--key", required=True, help="Path to RSA-2048 PEM private key")
    ap.add_argument("--rollback-index", type=int, default=0)
    ap.add_argument("--prop", action="append", default=[], help="KEY:VALUE property descriptor")
    args = ap.parse_args()

    with open(args.image, "rb") as f:
        img_data = f.read()

    orig_size = len(img_data)
    # Deterministic salt derived from image SHA-256 for reproducible builds.
    salt = hashlib.sha256(b"omnipha-avb-salt:" + img_data).digest()
    digest = hashlib.sha256(salt + img_data).digest()

    descriptors = bytearray()
    descriptors.extend(build_hash_descriptor(args.partition_name, orig_size, salt, digest))
    for item in args.prop:
        if ":" not in item:
            raise ValueError(f"--prop must be KEY:VALUE, got {item!r}")
        k, v = item.split(":", 1)
        descriptors.extend(build_prop_descriptor(k, v))

    modulus = read_rsa2048_modulus(args.key)
    pubkey_blob = encode_avb_rsa2048_pubkey(modulus)

    # Auxiliary block: descriptors followed by encoded RSA public key, padded to 64 bytes.
    aux_desc_off = 0
    aux_desc_sz = len(descriptors)
    aux_pk_off = aux_desc_sz
    aux_pk_sz = len(pubkey_blob)
    aux_raw = bytes(descriptors) + pubkey_blob
    aux_size = round_up(len(aux_raw), 64)
    aux_block = aux_raw + b"\x00" * (aux_size - len(aux_raw))

    # Authentication block: 32-byte hash + 256-byte RSA-2048 signature, padded to 64 bytes.
    auth_hash_off = 0
    auth_sig_off = AVB_SHA256_SIZE
    auth_size = round_up(AVB_SHA256_SIZE + AVB_RSA2048_SIG_SIZE, 64)

    header = struct.pack(
        "!4s2L2QL2Q2Q2Q2Q2QQLL47sx80x",
        AVB_MAGIC,
        1,  # required_libavb_version_major
        0,  # required_libavb_version_minor
        auth_size,
        aux_size,
        AVB_ALG_SHA256_RSA2048,
        auth_hash_off,
        AVB_SHA256_SIZE,
        auth_sig_off,
        AVB_RSA2048_SIG_SIZE,
        aux_pk_off,
        aux_pk_sz,
        0,  # public_key_metadata_offset
        0,  # public_key_metadata_size
        aux_desc_off,
        aux_desc_sz,
        args.rollback_index,
        0,  # flags
        0,  # rollback_index_location
        b"omnipha-avb-footer 1.0",
    )
    assert len(header) == AVB_HEADER_SIZE

    to_sign = header + aux_block
    vbmeta_hash = hashlib.sha256(to_sign).digest()
    vbmeta_sig = rsa_sign_sha256(args.key, to_sign)
    auth_raw = vbmeta_hash + vbmeta_sig
    auth_block = auth_raw + b"\x00" * (auth_size - len(auth_raw))

    vbmeta_blob = header + auth_block + aux_block
    vbmeta_off = round_up(orig_size, 4096)
    vbmeta_end = vbmeta_off + len(vbmeta_blob)
    footer_off = args.partition_size - AVB_FOOTER_SIZE
    if vbmeta_end > footer_off:
        raise RuntimeError(
            f"image+vbmeta ({vbmeta_end}) exceeds partition_size - 64 ({footer_off})"
        )

    footer = struct.pack(
        "!4s2LQQQ28x",
        AVB_FOOTER_MAGIC,
        1,
        0,
        orig_size,
        vbmeta_off,
        len(vbmeta_blob),
    )
    assert len(footer) == AVB_FOOTER_SIZE

    with open(args.image, "r+b") as f:
        f.seek(vbmeta_off)
        f.write(vbmeta_blob)
        f.seek(footer_off)
        f.write(footer)
        f.truncate(args.partition_size)

    return 0


if __name__ == "__main__":
    sys.exit(main())
