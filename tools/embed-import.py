import pathlib
import sys

MAX_SIZE = 512

if len(sys.argv) != 2:
    print("Usage: python3 tools/embed-import.py <file.aef|file.hle>")
    sys.exit(1)

source = pathlib.Path(sys.argv[1])

if source.suffix.lower() not in (".aef", ".hle"):
    print("Error: expected .aef or .hle file")
    sys.exit(1)

if not source.is_file():
    print("Error: file not found:", source)
    sys.exit(1)

data = source.read_bytes()

if not data:
    print("Error: file is empty")
    sys.exit(1)

if len(data) > MAX_SIZE:
    print("Error: file exceeds 512-byte HALORFS limit")
    sys.exit(1)

output = pathlib.Path("kernel/import_blob.h")

lines = [
    "#ifndef ANGEL_IMPORT_BLOB_H",
    "#define ANGEL_IMPORT_BLOB_H",
    "",
    "#include <stdint.h>",
    "",
    "static const uint8_t aos_import_data[] = {"
]

for offset in range(0, len(data), 12):
    chunk = data[offset:offset + 12]
    lines.append("    " + ", ".join(
        "0x{:02X}".format(byte) for byte in chunk
    ) + ",")

lines.extend([
    "};",
    "",
    "static const uint32_t aos_import_size = {};".format(len(data)),
    "",
    "#endif"
])

output.write_text("\n".join(lines) + "\n")

print("AngelOS import image generated.")
print("Source:", source)
print("Output:", output)
print("Size:", len(data), "bytes")