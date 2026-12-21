#!/usr/bin/env python3
"""Signs a release's SHA256SUMS.txt in CI with the UPDATE_SIGNING_KEY secret.

The key is the base64 BCRYPT_ECCPRIVATE_BLOB written by scripts/new-update-key.ps1 ('ECS2', key size
32, X, Y, d). The signature is what src/update_signature.cpp checks: ECDSA P-256 over SHA-256 of the
file's bytes, 64 bytes r || s, base64. Before signing, every file listed in SHA256SUMS.txt must exist
next to it with the listed hash.

Usage: UPDATE_SIGNING_KEY=... sign-update.py SHA256SUMS.txt SHA256SUMS.txt.sig
"""
import base64
import hashlib
import os
import struct
import sys

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature, encode_dss_signature


def load_key(text: str) -> ec.EllipticCurvePrivateKey:
    blob = base64.b64decode(text.strip(), validate=True)
    if len(blob) != 104 or blob[:4] != b"ECS2" or struct.unpack("<I", blob[4:8])[0] != 32:
        raise SystemExit("UPDATE_SIGNING_KEY is not a key made by scripts/new-update-key.ps1")
    x, y, d = blob[8:40], blob[40:72], blob[72:104]
    key = ec.derive_private_key(int.from_bytes(d, "big"), ec.SECP256R1())
    numbers = key.public_key().public_numbers()
    if numbers.x.to_bytes(32, "big") != x or numbers.y.to_bytes(32, "big") != y:
        raise SystemExit("UPDATE_SIGNING_KEY is damaged: its public part does not match")
    return key


def check_sums(path: str) -> None:
    folder = os.path.dirname(os.path.abspath(path))
    with open(path, "rb") as f:
        lines = f.read().decode("ascii").splitlines()
    if not lines:
        raise SystemExit("SHA256SUMS.txt is empty")
    for line in lines:
        digest, name = line[:64], line[66:]
        if len(line) < 67 or line[64:66] not in ("  ", " *") or os.path.basename(name) != name:
            raise SystemExit(f"unexpected line in SHA256SUMS.txt: {line!r}")
        with open(os.path.join(folder, name), "rb") as f:
            if hashlib.sha256(f.read()).hexdigest() != digest.lower():
                raise SystemExit(f"{name} does not match SHA256SUMS.txt")


def main() -> None:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    sums, out = sys.argv[1], sys.argv[2]
    key = load_key(os.environ.get("UPDATE_SIGNING_KEY", ""))
    check_sums(sums)
    with open(sums, "rb") as f:
        data = f.read()
    r, s = decode_dss_signature(key.sign(data, ec.ECDSA(hashes.SHA256())))
    signature = r.to_bytes(32, "big") + s.to_bytes(32, "big")
    key.public_key().verify(encode_dss_signature(r, s), data, ec.ECDSA(hashes.SHA256()))  # raises if bad
    with open(out, "w", encoding="ascii", newline="\n") as f:
        f.write(base64.b64encode(signature).decode("ascii") + "\n")
    print(f"signed {sums} -> {out}")


if __name__ == "__main__":
    main()
