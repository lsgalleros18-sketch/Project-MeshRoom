from pathlib import Path
import gzip
source = Path(__file__).with_name("index.html")
target = source.with_name("app_gz")
compressed = gzip.compress(source.read_bytes(), compresslevel=9, mtime=0)
target.write_bytes(compressed)
lines = [", ".join(f"0x{b:02x}" for b in compressed[i:i+16]) for i in range(0, len(compressed), 16)]
Path(__file__).parents[1].joinpath("web_assets.c").write_text(
    '#include <stddef.h>\n#include <stdint.h>\nconst uint8_t web_app_gz[] = {\n' +
    ",\n".join(lines) + '\n};\nconst size_t web_app_gz_size = sizeof(web_app_gz);\n',
    encoding="ascii")
