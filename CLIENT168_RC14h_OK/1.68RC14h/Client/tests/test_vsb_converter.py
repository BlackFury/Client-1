"""Regression tests for the VSB reader and absolute-offset XOR."""
import hashlib
import io
from pathlib import Path
import runpy
import struct
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "Convertir-audio-T5C.py"
if not SCRIPT.is_file():  # standalone local test beside the converter
    SCRIPT = Path(__file__).with_name("Convertir-audio-T5C.py")
converter = runpy.run_path(str(SCRIPT))
KEYS = converter["VSB_KEYS"]
PAGE = 4096
PERIOD = PAGE * 4096


def fixture():
    # The index crosses a 4 KiB boundary; the PCM crosses the 16 MiB wrap.
    entries = [b"effect-%03d-with-padding" % i for i in range(160)]
    entries.append(b"Sadness Music")
    payload = bytes(range(256)) * 16
    offset = PERIOD - 17
    index = struct.pack("<I", len(entries))
    for name in entries:
        index += bytes([len(name)]) + name + struct.pack(
            "<IIHB", offset, len(payload), 44100, 16)
    assert len(index) > PAGE
    plain = index.ljust(offset, bytes(1)) + payload
    # Encode independently of VsbReader, by iterating the entire file pages.
    encrypted = bytearray()
    for pos in range(0, len(plain), PAGE):
        key = KEYS[(pos // PAGE) % 4096]
        encrypted.extend(plain[pos:pos + PAGE].translate(
            bytes(n ^ key for n in range(256))))
    return plain, bytes(encrypted), offset, payload


class VsbReaderTests(unittest.TestCase):
    def test_native_key_table(self):
        # SHA256 of the full 4096-key table produced by the historical
        # C++ RandomTable<4096> implementation with its original constants.
        self.assertEqual(hashlib.sha256(KEYS).hexdigest(),
                         "3662e78ffc8e761ef69ec99ca1b41c8d5f0d0136c25574cfd626007fa4a42a73")

    def test_plain_and_encrypted(self):
        plain, encrypted, offset, payload = fixture()
        for data, expected in ((encrypted, "XOR T4C"), (plain, "non chiffré")):
            with self.subTest(format=expected):
                view, entries, label = converter["detect_index"](io.BytesIO(data))
                self.assertEqual(label, expected)
                self.assertEqual(len(entries), 161)
                self.assertEqual(entries[b"sadness music"],
                                 (b"Sadness Music", offset, len(payload), 44100, 16))
                view.seek(offset)
                self.assertEqual(view.read(len(payload)), payload)
                view.seek(PERIOD - 1)
                self.assertEqual(view.read(3), plain[PERIOD-1:PERIOD+2])
                view.seek(PAGE - 2)
                self.assertEqual(view.read(5), plain[PAGE-2:PAGE+3])

    def test_invalid_archive(self):
        for data in (b"", bytes(128), struct.pack("<I", 999999) + bytes(32)):
            with self.subTest(data=len(data)):
                with self.assertRaisesRegex(ValueError, "Format VSB non reconnu"):
                    converter["detect_index"](io.BytesIO(data))


if __name__ == "__main__":
    unittest.main()
