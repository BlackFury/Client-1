#!/usr/bin/env python3
"""Convert selected sounds from a locally installed, decompressed T4C VSB.
Requires FFmpeg with libvorbis. Never changes the VSB or overwrites an Ogg.
"""
import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

MUSIC = {s.encode("ascii") for s in (
    "boss music", "outdoors music", "forest music", "dungeons music",
    "caverns music", "sadness music", "noises music",
)}
MAX_COMPRESSED = 32 * 1024 * 1024
MAX_PCM = 512 * 1024 * 1024


# Identical to the historical client's RandomTable<4096> created with
# CreateRandom(0, 255, 666666), used by both MemMapFile and DecriptVSB.
# In C++ Seed is an unsigned 32-bit integer, so multiplication wraps;
# MaxValue is exclusive (modulo 255, not 256). Each 4096-byte file page
# uses one XOR value, and the 4096-entry table repeats every 16 MiB.
VSB_PAGE = 4096
VSB_PAGES = 4096


def vsb_xor_keys():
    seed = 666666
    keys = []
    for _ in range(VSB_PAGES):
        seed = (seed * 7563921 + 1) & 0xFFFFFFFF
        keys.append(seed % 255)
    return bytes(keys)


VSB_KEYS = vsb_xor_keys()
XOR_TRANSLATIONS = tuple(bytes(v ^ k for v in range(256)) for k in range(255))


class VsbReader:
    """Read-only byte view of the existing VSB; never creates a decoded
    temporary archive. Use absolute file positions, including in the index.
    """
    def __init__(self, file, encrypted=True):
        self.file = file
        self.encrypted = encrypted

    def seek(self, offset, whence=0):
        return self.file.seek(offset, whence)

    def tell(self):
        return self.file.tell()

    def read(self, length):
        offset = self.file.tell()
        data = self.file.read(length)
        if not self.encrypted or not data:
            return data
        result = bytearray()
        pos = 0
        while pos < len(data):
            absolute = offset + pos
            n = min(len(data) - pos, VSB_PAGE - absolute % VSB_PAGE)
            key = VSB_KEYS[(absolute // VSB_PAGE) % VSB_PAGES]
            result.extend(data[pos:pos+n].translate(XOR_TRANSLATIONS[key]))
            pos += n
        return bytes(result)


def detect_index(raw):
    """Try the actual installed format first, then plain development VSB.
    Both candidates undergo complete index and file-range validation.
    """
    errors = []
    for encrypted, label in ((True, "XOR T4C"), (False, "non chiffré")):
        view = VsbReader(raw, encrypted)
        try:
            entries = read_index(view)
            return view, entries, label
        except ValueError as exc:
            errors.append(f"{label} : {exc}")
    raise ValueError("Format VSB non reconnu (" + " ; ".join(errors) + ")")


def take(f, n):
    b = f.read(n)
    if len(b) != n:
        raise ValueError("VSB tronqué")
    return b


def filename(raw):
    raw = raw.lower()
    if not raw or len(raw) > 80 or b"\0" in raw:
        raise ValueError("Identifiant audio trop long ou invalide")
    name = "s-" + "".join(chr(c) if c in b"abcdefghijklmnopqrstuvwxyz0123456789 _-" else f"~{c:02x}" for c in raw) + ".ogg"
    if len("gamefiles\\audio\\" + name) >= 260:
        raise ValueError("Chemin audio trop long pour le client")
    return name


def read_index(f):
    f.seek(0, 2)
    size = f.tell()
    f.seek(0)
    count, = struct.unpack("<I", take(f, 4))
    if not 0 < count <= min(100000, (size - 4) // 12):
        raise ValueError("Nombre d'entrées VSB invalide")
    entries = {}
    for _ in range(count):
        raw = take(f, take(f, 1)[0])
        offset, length, rate, bits = struct.unpack("<IIHB", take(f, 11))
        key = raw.lower()
        if not raw or b"\0" in raw or key in entries:
            raise ValueError("Identifiant VSB vide ou en double")
        entries[key] = (raw, offset, length, rate, bits)
    index_end = f.tell()
    for raw, offset, length, rate, bits in entries.values():
        if offset < index_end or offset + length > size:
            raise ValueError(f"Plage VSB invalide : {raw!r}")
    return entries


def verify_ogg(path, rate, channels, frames):
    if path.stat().st_size > MAX_COMPRESSED:
        raise ValueError("Ogg trop volumineux pour le client")
    with path.open("rb") as f:
        first = True
        eos = None
        while h := f.read(27):
            if len(h) != 27 or h[:4] != b"OggS" or eos is not None:
                raise ValueError("Structure Ogg invalide")
            laces = take(f, h[26])
            payload = take(f, sum(laces))
            if first:
                if len(payload) < 30 or payload[:7] != b"\x01vorbis" or payload[11] != channels or struct.unpack_from("<I", payload, 12)[0] != rate:
                    raise ValueError("Format Vorbis inattendu")
                first = False
            if h[5] & 4:
                eos = struct.unpack_from("<Q", h, 6)[0]
        if eos != frames:
            raise ValueError(f"Durée PCM modifiée : {eos} au lieu de {frames} images audio")


def convert(f, entry, channels, out, ffmpeg):
    raw, offset, length, rate, bits = entry
    block = channels * (bits // 8)
    if bits not in (8, 16) or not 8000 <= rate <= 192000 or not length or length > MAX_PCM or length % block:
        raise ValueError(f"PCM invalide : {raw!r}")
    target = out / filename(raw)
    if target.exists():
        print(f"Conservé (existe déjà) : {target}")
        return
    out.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(suffix=".ogg", dir=out)
    os.close(fd)
    temp = Path(tmp_name)
    try:
        cmd = [ffmpeg, "-hide_banner", "-loglevel", "error", "-f", "u8" if bits == 8 else "s16le",
               "-ar", str(rate), "-ac", str(channels), "-i", "pipe:0",
               "-map_metadata", "-1", "-c:a", "libvorbis", "-q:a", "5", "-f", "ogg", "-y", str(temp)]
        f.seek(offset)
        with subprocess.Popen(cmd, stdin=subprocess.PIPE) as proc:
            try:
                remaining = length
                while remaining:
                    data = take(f, min(remaining, 1024 * 1024))
                    proc.stdin.write(data)
                    remaining -= len(data)
                proc.stdin.close()
                if proc.wait():
                    raise RuntimeError("Échec FFmpeg")
            except BaseException:
                proc.kill()
                proc.wait()
                raise
        verify_ogg(temp, rate, channels, length // block)
        # Exclusive destination; do not overwrite an existing custom asset.
        os.link(temp, target)
        print(f"{raw.decode('cp1252', errors='replace')} -> {target} ({target.stat().st_size} octets)")
    finally:
        temp.unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--vsb", type=Path, default=Path("gamefiles/T4CGameFile.vsb"))
    parser.add_argument("--out", type=Path, default=Path("gamefiles/audio"))
    action = parser.add_mutually_exclusive_group(required=True)
    action.add_argument("--list", action="store_true", help="Lister les identifiants sans conversion")
    action.add_argument("--music", action="store_true", help="Convertir les sept musiques stéréo reconnues")
    action.add_argument("--id", action="append", help="Convertir un identifiant exact (répétable)")
    parser.add_argument("--channels", type=int, choices=(1, 2), help="Obligatoire pour un identifiant qui n'est pas une musique connue")
    parser.add_argument("--ffmpeg", default="ffmpeg", help="Chemin de ffmpeg.exe si absent du PATH")
    args = parser.parse_args()
    with args.vsb.open("rb") as raw:
        f, entries, label = detect_index(raw)
        print(f"VSB reconnu : {label} — {len(entries)} entrées")
        if args.list:
            for raw, offset, length, rate, bits in entries.values():
                print(f"{raw.decode('cp1252', errors='replace')} | {rate} Hz | {bits} bits | {length} octets")
            return
        if not shutil.which(args.ffmpeg) and not Path(args.ffmpeg).is_file():
            raise ValueError("FFmpeg introuvable. Installe-le ou indique --ffmpeg chemin\\ffmpeg.exe.")
        if args.music:
            selected = sorted(MUSIC & entries.keys())
            if not selected:
                raise ValueError("Aucune des musiques reconnues n'est présente dans cette archive")
        else:
            selected = [name.encode("cp1252").lower() for name in args.id]
        for key in selected:
            if key not in entries:
                raise ValueError(f"Identifiant absent : {key!r}")
            if key in MUSIC:
                channels = 2
                if args.channels is not None and args.channels != 2:
                    raise ValueError("Une musique connue doit rester stéréo")
            elif args.channels:
                channels = args.channels
            else:
                raise ValueError("Le VSB ne stocke pas le nombre de canaux. Indique --channels 1 ou 2.")
            convert(f, entries[key], channels, args.out, args.ffmpeg)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, RuntimeError) as e:
        raise SystemExit(f"Conversion arrêtée : {e}")
