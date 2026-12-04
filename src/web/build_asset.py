from pathlib import Path
import gzip
web_dir = Path(__file__).parent
source = web_dir / "index.html"
target = web_dir / "app_gz"
html = source.read_text(encoding="utf-8")
html = html.replace('<link rel="stylesheet" href="app.css" />', '<style>\n' + (web_dir / "app.css").read_text(encoding="utf-8") + '\n</style>')
html = html.replace('<script src="app.js"></script>', '<script>\n' + (web_dir / "app.js").read_text(encoding="utf-8") + '\n</script>')
compressed = gzip.compress(html.encode("utf-8"), compresslevel=9, mtime=0)
target.write_bytes(compressed)
lines = [", ".join(f"0x{b:02x}" for b in compressed[i:i+16]) for i in range(0, len(compressed), 16)]
(web_dir.parent / "web_assets.c").write_text(
    '#include <stddef.h>\n#include <stdint.h>\nconst uint8_t web_app_gz[] = {\n' +
    ",\n".join(lines) + '\n};\nconst size_t web_app_gz_size = sizeof(web_app_gz);\n',
    encoding="ascii")
