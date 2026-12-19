#!/usr/bin/env python3
"""Read PS4 SCECAF Backup and Restore volumes; extract raw CAF blobs on a PC.

This does not reconstruct the original PS4 paths or install/restore anything.
Only the selected backup directory is read; output must be a new directory.
"""
import argparse
import glob
import hashlib
import hmac
import json
import os
from pathlib import Path
import re
import struct
import sys

try:
    from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
except ImportError as exc:
    raise SystemExit("Install cryptography: python3 -m pip install cryptography") from exc


VOLUME = 4294901760  # 4 GiB - 64 KiB, PS4 CAF volume boundary
MAGIC = b"SCECAF\0\0"
CHUNK = 65536
MAX_HEADER = 64 * 1024 * 1024
HASH_KEY = bytes.fromhex(
    "1f18c970d000ac7e6fcc1a8cdd89b4fecda133a10ec8f525982223f5861f0200"
)
CIPHER_KEY = bytes.fromhex("79c8ccc889a1540d4f2e27bb614fd653")


class FormatError(ValueError):
    pass


PART_NAME = re.compile(r"archive(?:[0-9]{4})?\.dat\Z", re.IGNORECASE)


def discover(inputs):
    """Find backup slots; every directory is an independent CAF volume set."""
    slots = set()
    for raw in inputs:
        matches = glob.glob(raw) if glob.has_magic(raw) else [raw]
        if not matches:
            raise FormatError(f"no archive matches: {raw}")
        for match in matches:
            path = Path(match).resolve(strict=True)
            if path.is_file():
                if not PART_NAME.fullmatch(path.name):
                    raise FormatError(f"not an archive volume: {path.name}")
                slots.add(path.parent)
                continue
            if not path.is_dir():
                raise FormatError(f"not a backup directory: {path}")
            # A selected slot wins over any children; no volumes cross slots.
            candidates = [path]
            standard = path / "PS4" / "EXPORT" / "BACKUP"
            if standard.is_dir():
                candidates.append(standard)
            for parent in candidates:
                if (parent / "archive.dat").is_file():
                    slots.add(parent)
                    break
                slots.update(child for child in parent.iterdir()
                             if child.is_dir() and not child.is_symlink()
                             and (child / "archive.dat").is_file())
    if not slots:
        raise FormatError("no archive.dat found in the selected folder or its backup slots")
    return sorted(slots)


class Volumes:
    def __init__(self, path):
        path = Path(path).resolve(strict=True)
        self.folder = path if path.is_dir() else path.parent
        self.handles = {}
        self.sizes = {}
        if not (self.folder / "archive.dat").is_file():
            raise FormatError("archive.dat is missing from this directory")

    def name(self, number):
        if number < 0 or number > 9999:
            raise FormatError("volume number exceeds archive9999.dat")
        return "archive.dat" if number == 0 else f"archive{number:04d}.dat"

    def read(self, offset, length):
        if length < 0 or offset < 0:
            raise FormatError("negative offset or length")
        result = bytearray()
        while length:
            number, within = divmod(offset, VOLUME)
            count = min(length, VOLUME - within)
            if number not in self.handles:
                path = self.folder / self.name(number)
                if path.is_symlink() or not path.is_file():
                    raise FormatError(f"missing regular volume: {path.name}")
                self.handles[number] = path.open("rb")
                self.sizes[number] = path.stat().st_size
            if within + count > self.sizes[number]:
                raise FormatError(f"short volume: {self.name(number)} at {within}")
            handle = self.handles[number]
            handle.seek(within)
            data = handle.read(count)
            if len(data) != count:
                raise FormatError(f"short read: {self.name(number)}")
            result.extend(data)
            offset += count
            length -= count
        return bytes(result)

    def close(self):
        for handle in self.handles.values():
            handle.close()


def parse(volumes):
    raw = volumes.read(0, 48)
    magic, version, hasher, count, data_start, total_size = struct.unpack("<8s5Q", raw)
    if magic != MAGIC or version != 1 or hasher != 1:
        raise FormatError("unsupported PS4 SCECAF header")
    header_size = 48 + count * (64 + 48) + 32
    if not count or header_size > MAX_HEADER or data_start != header_size or total_size < data_start:
        raise FormatError("invalid CAF table or payload bounds")
    metadata = volumes.read(0, header_size)
    expected_header = metadata[-32:]
    header_ok = hmac.compare_digest(
        hmac.digest(HASH_KEY, metadata[:-32], "sha256"), expected_header
    )
    segments = []
    for pos in range(count):
        row = metadata[48 + pos * 64:48 + (pos + 1) * 64]
        index, offset, padded, algorithm, cipher, iv, size = struct.unpack("<5Q16sQ", row)
        sig_off = 48 + count * 64 + pos * 48
        signed_index, signature, padding = struct.unpack("<Q32sQ", metadata[sig_off:sig_off + 48])
        if index != signed_index or algorithm != 2 or cipher != 1:
            raise FormatError(f"unsupported CAF segment {pos} parameters")
        if (not size or size > padded or offset < data_start or
                offset > total_size or padded > total_size - offset):
            raise FormatError(f"invalid CAF segment {pos} bounds")
        segments.append((index, offset, padded, iv, size, signature))
    return header_ok, segments


def extract_segment(volumes, segment, destination, allow_unverified):
    index, offset, padded, iv, size, signature = segment
    mac = hmac.new(HASH_KEY, digestmod="sha256")
    padded_mac = hmac.new(HASH_KEY, digestmod="sha256")
    decoder = Cipher(algorithms.AES(CIPHER_KEY), modes.CBC(iv)).decryptor()
    tail_cipher = iv
    digest = hashlib.sha256()
    written = 0
    temp = destination.with_name(destination.name + ".partial")
    if temp.exists() or destination.exists():
        raise FormatError(f"output already exists: {destination.name}")
    try:
        with temp.open("xb") as out:
            remaining = size
            position = offset
            while remaining >= 16:
                n = min(CHUNK, remaining & ~15)
                encrypted = volumes.read(position, n)
                mac.update(encrypted)
                padded_mac.update(encrypted)
                tail_cipher = encrypted[-16:]
                clear = decoder.update(encrypted)
                out.write(clear)
                digest.update(clear)
                written += len(clear)
                position += n
                remaining -= n
            decoder.finalize()
            if remaining:
                encrypted = volumes.read(position, remaining)
                mac.update(encrypted)
                padded_mac.update(encrypted)
                mask = Cipher(algorithms.AES(CIPHER_KEY), modes.ECB()).encryptor().update(tail_cipher)
                clear = bytes(x ^ y for x, y in zip(encrypted, mask))
                out.write(clear)
                digest.update(clear)
                written += len(clear)
                position += remaining
            for start in range(size, padded, CHUNK):
                padded_mac.update(volumes.read(offset + start, min(CHUNK, padded - start)))
            verified = (hmac.compare_digest(mac.digest(), signature) or
                        hmac.compare_digest(padded_mac.digest(), signature))
            if not verified and not allow_unverified:
                raise FormatError(f"segment {index} HMAC differs; use --allow-unverified only for research")
            out.flush()
            os.fsync(out.fileno())
        temp.rename(destination)
        return {"index": index, "size": written, "sha256": digest.hexdigest(),
                "hmac": "verified" if verified else "unverified"}
    finally:
        temp.unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description="PS4 SCECAF raw blob extractor (PC/Termux)")
    parser.add_argument("archives", nargs="+", help="backup folder, archive*.dat, or multiple volumes")
    parser.add_argument("--output", help="new output folder; omit for inspection")
    parser.add_argument("--allow-unverified", action="store_true",
                        help="extract when the experimental CAF HMAC check differs")
    args = parser.parse_args(argv)
    paths = args.archives[:]
    output = args.output
    # Keep the original two-positional-argument invocation working.
    if output is None and len(paths) == 2 and not glob.has_magic(paths[-1]):
        last = Path(paths[-1])
        if (not PART_NAME.fullmatch(last.name) and
                (not last.exists() or (last / "segments.json").exists())):
            output = paths.pop()
    folders = discover(paths)
    root = Path(output).resolve() if output else None
    if root:
        if root.exists():
            raise FormatError(f"output already exists: {root}")
        if any(root == folder or folder in root.parents for folder in folders):
            raise FormatError("output must be outside every original backup directory")
        if len(folders) > 1 and len({folder.name for folder in folders}) != len(folders):
            raise FormatError("backup slot names collide; select one parent at a time")
    results = []
    for folder in folders:
        volumes = Volumes(folder)
        try:
            header_ok, segments = parse(volumes)
            result = {"format": "PS4_SCECAF_RAW_BLOBS", "folder": str(folder), "header_hmac":
                      "verified" if header_ok else "unverified", "segments": len(segments),
                      "total_bytes": sum(s[4] for s in segments)}
            if root:
                if not header_ok and not args.allow_unverified:
                    raise FormatError(f"header HMAC differs in {folder}")
                target = root / folder.name if len(folders) > 1 else root
                target.mkdir(parents=True, exist_ok=False)
                result["blobs"] = []
                for pos, segment in enumerate(segments):
                    name = f"blob{pos:05d}.bin"
                    result["blobs"].append(extract_segment(volumes, segment, target / name,
                                                           args.allow_unverified))
                (target / "segments.json").write_text(json.dumps(result, indent=2) + "\n")
            results.append(result)
        finally:
            volumes.close()
    print(json.dumps(results[0] if len(results) == 1 else {"backups": results}, indent=2))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (FormatError, OSError) as exc:
        raise SystemExit(f"BAR: {exc}") from exc
