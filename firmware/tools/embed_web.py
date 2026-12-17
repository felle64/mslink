# PlatformIO pre-build script: gzips web/index.html into include/web_index.h,
# so the page is part of the firmware (no separate filesystem upload).
Import("env")  # noqa: F821  (provided by PlatformIO)
import gzip
import os

proj = env.subst("$PROJECT_DIR")  # noqa: F821
src = os.path.join(proj, "web", "index.html")
dst = os.path.join(proj, "include", "web_index.h")

with open(src, "rb") as f:
    gz = gzip.compress(f.read(), compresslevel=9, mtime=0)

lines = ["// Generated from web/index.html by tools/embed_web.py. Do not edit.",
         "#pragma once", "#include <stddef.h>", "#include <stdint.h>",
         f"static const size_t WEB_INDEX_GZ_LEN = {len(gz)};",
         "static const uint8_t WEB_INDEX_GZ[] = {"]
for i in range(0, len(gz), 20):
    lines.append("  " + ",".join(f"0x{b:02x}" for b in gz[i:i + 20]) + ",")
lines.append("};")
text = "\n".join(lines) + "\n"

os.makedirs(os.path.dirname(dst), exist_ok=True)
old = open(dst).read() if os.path.exists(dst) else ""
if old != text:
    with open(dst, "w") as f:
        f.write(text)
    print(f"embed_web: {src} -> {dst} ({len(gz)} bytes gzipped)")
