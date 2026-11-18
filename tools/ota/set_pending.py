"""Mark the otadata entry that selects the boot slot as "new" (ESP_OTA_IMG_NEW) so the bootloader
treats the next boot as pending verify (rollback armed).

Why: otatool.py switch_ota_partition writes state UNDEFINED, which the bootloader treats like a
USB-flashed image (no rollback). A real OTA (esp_ota_set_boot_partition) writes NEW. This script
reproduces that for the bench tests in docs/BUILD.md. Run it AFTER otatool switch_ota_partition.

  python tools/ota/set_pending.py COM8
"""
import os, struct, subprocess, sys, tempfile

OTADATA, SIZE, ENTRY = 0xF000, 0x2000, 0x1000
NEW = 0x0

def esptool(port, *a):
    # no_reset: the caller resets the board itself (a reset while pending counts as a failed boot).
    tool = os.path.join(os.environ["IDF_PATH"], "components", "esptool_py", "esptool", "esptool.py")
    subprocess.check_call([sys.executable, tool, "--chip", "esp32s3", "--port", port, "--after", "no_reset", *a])

port = sys.argv[1]
tmp = os.path.join(tempfile.mkdtemp(), "otadata.bin")
esptool(port, "read_flash", hex(OTADATA), hex(SIZE), tmp)
d = bytearray(open(tmp, "rb").read())
seqs = [struct.unpack_from("<I", d, i * ENTRY)[0] for i in range(2)]
valid = [i for i, s in enumerate(seqs) if s != 0xFFFFFFFF]
if not valid:
    sys.exit("otadata is empty")
cur = max(valid, key=lambda i: seqs[i])
struct.pack_into("<I", d, cur * ENTRY + 24, NEW)   # ota_state field (after seq + 20-byte label)
open(tmp, "wb").write(d)
esptool(port, "write_flash", hex(OTADATA), tmp)
print("otadata entry %d (seq %d): state set to NEW (pending verify on next boot)" % (cur, seqs[cur]))
