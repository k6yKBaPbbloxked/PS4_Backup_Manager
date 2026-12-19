"""Synthetic SCECAF fixture: two raw blobs, one spanning a volume boundary."""
import hmac
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import stock_bar as bar


root = Path(sys.argv[1]) / "stock"
root.mkdir()
iv1 = bytes(range(16))
iv2 = bytes(range(16, 32))
plain1 = b"PS4 fixture raw segment 1"
plain2 = b"secondary blob!!"  # one full block


def encrypt(data, iv):
    full = len(data) // 16 * 16
    enc = Cipher(algorithms.AES(bar.CIPHER_KEY), modes.CBC(iv)).encryptor()
    head = enc.update(data[:full]) + enc.finalize()
    if full != len(data):
        seed = head[-16:] if head else iv
        mask = Cipher(algorithms.AES(bar.CIPHER_KEY), modes.ECB()).encryptor().update(seed)
        return head + bytes(a ^ b for a, b in zip(data[full:], mask))
    return head


enc1, enc2 = encrypt(plain1, iv1), encrypt(plain2, iv2)
header_size = 48 + 2 * (64 + 48) + 32
offset2 = bar.VOLUME - 8
size = offset2 + len(enc2)
header = struct.pack("<8s5Q", bar.MAGIC, 1, 1, 2, header_size, size)
table = b"".join([
    struct.pack("<5Q16sQ", 0, header_size, len(enc1), 2, 1, iv1, len(enc1)),
    struct.pack("<5Q16sQ", 1, offset2, len(enc2), 2, 1, iv2, len(enc2)),
])
signatures = b"".join(
    struct.pack("<Q32sQ", i, hmac.digest(bar.HASH_KEY, data, "sha256"), 0)
    for i, data in enumerate((enc1, enc2))
)
metadata = header + table + signatures
metadata += hmac.digest(bar.HASH_KEY, metadata, "sha256")
assert len(metadata) == header_size
with (root / "archive.dat").open("wb") as out:
    out.write(metadata)
    out.seek(header_size)
    out.write(enc1)
    out.seek(offset2)
    out.write(enc2[:8])
(root / "archive0001.dat").write_bytes(enc2[8:])
script = Path(bar.__file__)
inspection = json.loads(subprocess.check_output([sys.executable, script, root / "archive0001.dat"]))
assert inspection["segments"] == 2 and inspection["header_hmac"] == "verified"
target = root.parent / "recovered"
subprocess.check_call([sys.executable, script, root, target], stdout=subprocess.DEVNULL)
assert (target / "blob00000.bin").read_bytes() == plain1
assert (target / "blob00001.bin").read_bytes() == plain2
assert all(x["hmac"] == "verified" for x in json.loads((target / "segments.json").read_text())["blobs"])
assert subprocess.run([sys.executable, script, root, target], capture_output=True).returncode != 0
# The shell expands archive*.dat to several arguments; a quoted pattern works too.
for selection in ([str(root / "archive.dat"), str(root / "archive0001.dat")],
                  [str(root / "archive*.dat")]):
    result = json.loads(subprocess.check_output([sys.executable, script, *selection]))
    assert result["segments"] == 2 and result["folder"] == str(root)
parent = root.parent / "backup_slots"
for name in ("slot_a", "slot_b"):
    slot = parent / name
    slot.mkdir(parents=True)
    for part in ("archive.dat", "archive0001.dat"):
        os.link(root / part, slot / part)
found = json.loads(subprocess.check_output([sys.executable, script, parent]))
assert [Path(item["folder"]).name for item in found["backups"]] == ["slot_a", "slot_b"]
multi = root.parent / "multi_out"
subprocess.check_call([sys.executable, script, parent, "--output", multi], stdout=subprocess.DEVNULL)
for name in ("slot_a", "slot_b"):
    assert (multi / name / "blob00000.bin").read_bytes() == plain1
    assert (multi / name / "blob00001.bin").read_bytes() == plain2
usb = root.parent / "USB" / "PS4" / "EXPORT" / "BACKUP"
usb.mkdir(parents=True)
(usb / "slot_a").mkdir()
for part in ("archive.dat", "archive0001.dat"):
    os.link(root / part, usb / "slot_a" / part)
assert len(json.loads(subprocess.check_output([sys.executable, script, usb.parents[2]]))["folder"]) > 0
(root / "archive0001.dat").write_bytes(b"corrupt!!")
assert subprocess.run([sys.executable, script, root, root.parent / "corrupt"], capture_output=True).returncode != 0
assert not (root.parent / "corrupt" / "blob00001.bin").exists()
print("PASS: stock CAF extraction, slot discovery, globs, split volume, HMAC and corruption")
