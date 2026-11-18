# Independent check of the ZIP written by test_zip_store.c, using Python's zipfile.
# Usage: python -I zip_check.py <archive.zip>
# Expects the three entries that the C test writes (same names, bytes and date).
import sys
import zipfile

NAV = b"utc_iso,uptime_ms\n2026-11-18T10:00:00.000Z,1000\n"
PATTERN = bytes((i * 31 + 7) & 0xFF for i in range(20000))
EXPECT = [
    ("nav.csv", NAV),
    ("pattern.bin", PATTERN),
    ("engine.csv", b""),
]


def main(path):
    z = zipfile.ZipFile(path)
    bad = z.testzip()
    if bad is not None:
        print("CRC error in", bad)
        return 1
    infos = z.infolist()
    if [i.filename for i in infos] != [n for n, _ in EXPECT]:
        print("names differ:", [i.filename for i in infos])
        return 1
    for info, (name, data) in zip(infos, EXPECT):
        got = z.read(info)
        if got != data:
            print("content differs:", name, len(got), len(data))
            return 1
        if info.compress_type != zipfile.ZIP_STORED:
            print("not STORED:", name)
            return 1
        if not (info.flag_bits & 0x08):
            print("no data descriptor flag:", name)
            return 1
        if info.date_time != (2026, 11, 18, 10, 0, 0):
            print("date/time:", name, info.date_time)
            return 1
    print("python zipfile OK:", ", ".join(f"{i.filename} {i.file_size} B" for i in infos))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
