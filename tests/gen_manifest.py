#!/usr/bin/env python3
"""Emit manifest variants for tests/run-tests.sh: one valid, the rest broken in
one way each. Keys come from $POP_KEYS (default keys/).

    tests/gen_manifest.py good|wrong-key|rotated|tampered|bad-cert|... > out
"""

import hashlib
import os
import pathlib
import sys

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

REPO = pathlib.Path(__file__).resolve().parent.parent
KEYS = pathlib.Path(os.environ.get("POP_KEYS", REPO / "keys"))

PAYLOAD = b"not a real payload, only its hash matters here"


def build(release_key, root_key, body=None):
    digest = hashlib.blake2s(PAYLOAD).digest()
    if body is None:
        body = (
            "pop-manifest 1\n"
            "min_loader_version 1\n"
            f"payload {digest.hex()} {len(PAYLOAD)}\n"
        ).encode()

    release_pub = release_key.public_key().public_bytes_raw()
    return (release_pub, root_key.sign(release_pub), release_key.sign(body), body)


def assemble(pub, cert_sig, body_sig, body):
    return (f"pop-cert {pub.hex()} {cert_sig.hex()}\n".encode()
            + f"pop-sig {body_sig.hex()}\n".encode()
            + body)


def main():
    mode = sys.argv[1]

    root = Ed25519PrivateKey.from_private_bytes((KEYS / "root.key").read_bytes())
    release = Ed25519PrivateKey.from_private_bytes((KEYS / "release.key").read_bytes())

    if mode == "good":
        out = assemble(*build(release, root))

    elif mode == "wrong-key":
        # Self-consistent, but certified by a root the loader does not know.
        rogue_root = Ed25519PrivateKey.generate()
        rogue_release = Ed25519PrivateKey.generate()
        out = assemble(*build(rogue_release, rogue_root))

    elif mode == "rotated":
        # New release key certified by the real root. Must be accepted, so
        # keys can rotate without reburning discs.
        out = assemble(*build(Ed25519PrivateKey.generate(), root))

    elif mode == "tampered":
        # Signed honestly, then the payload size edited afterwards.
        pub, cert_sig, body_sig, body = build(release, root)
        body = body.replace(f"{len(PAYLOAD)}\n".encode(), b"999999\n")
        out = assemble(pub, cert_sig, body_sig, body)

    elif mode == "bad-cert":
        pub, cert_sig, body_sig, body = build(release, root)
        cert_sig = bytes([cert_sig[0] ^ 0x01]) + cert_sig[1:]
        out = assemble(pub, cert_sig, body_sig, body)

    elif mode == "trailing-cert":
        # Valid signatures, but junk after the certificate signature.
        pub, cert_sig, body_sig, body = build(release, root)
        out = assemble(pub, cert_sig, body_sig, body).replace(b"\npop-sig", b"x\npop-sig", 1)

    elif mode == "bad-size":
        out = assemble(*build(release, root, (
            "pop-manifest 1\nmin_loader_version 1\n"
            f"payload {hashlib.blake2s(PAYLOAD).hexdigest()} 12abc\n").encode()))

    elif mode == "huge-size":
        out = assemble(*build(release, root, (
            "pop-manifest 1\nmin_loader_version 1\n"
            f"payload {hashlib.blake2s(PAYLOAD).hexdigest()} 99999999999\n").encode()))

    elif mode == "truncated":
        out = assemble(*build(release, root))[:80]

    elif mode == "garbage":
        out = b"<!doctype html>\n<html><body>404 Not Found</body></html>\n"

    else:
        sys.exit(f"unknown mode {mode}")

    sys.stdout.buffer.write(out)


if __name__ == "__main__":
    main()
