# Embarque la webapp (dossier public/) dans le firmware, compressée en gzip,
# pour que la barrette la serve elle-même en mode direct.
import gzip
import os

Import("env")  # noqa: F821 (fourni par PlatformIO)

FILES = [
    ("/", "index.html", "text/html; charset=utf-8"),
    ("/app.js", "app.js", "text/javascript; charset=utf-8"),
    ("/render.js", "render.js", "text/javascript; charset=utf-8"),
    ("/gif.js", "gif.js", "text/javascript; charset=utf-8"),
    ("/usb.js", "usb.js", "text/javascript; charset=utf-8"),
    ("/ble.js", "ble.js", "text/javascript; charset=utf-8"),
    ("/webusb.js", "webusb.js", "text/javascript; charset=utf-8"),
    ("/style.css", "style.css", "text/css; charset=utf-8"),
    ("/favicon.svg", "favicon.svg", "image/svg+xml"),
    ("/mentions-legales", "mentions-legales.html", "text/html; charset=utf-8"),
    ("/confidentialite", "confidentialite.html", "text/html; charset=utf-8"),
    ("/fonts/geist.woff2", "fonts/geist.woff2", "font/woff2"),
    ("/fonts/doto.woff2", "fonts/doto.woff2", "font/woff2"),
]

project = env["PROJECT_DIR"]  # noqa: F821
public = os.path.join(project, "..", "public")
out = os.path.join(project, "src", "web_files.h")

lines = ["// Généré par tools/embed_web.py à chaque compilation : ne pas modifier.", "#pragma once", "#include <Arduino.h>", ""]
table = []
for i, (route, name, mime) in enumerate(FILES):
    with open(os.path.join(public, name), "rb") as f:
        data = gzip.compress(f.read(), 9, mtime=0)
    body = ",".join(str(b) for b in data)
    lines.append(f"static const uint8_t WEB_{i}[] PROGMEM = {{{body}}};")
    table.append(f'  {{"{route}", "{mime}", WEB_{i}, {len(data)}}},')

lines += [
    "",
    "struct WebFile { const char *route; const char *mime; const uint8_t *data; size_t size; };",
    "static const WebFile WEB_FILES[] = {",
    *table,
    "};",
    f"static const size_t WEB_FILE_COUNT = {len(FILES)};",
    "",
]
with open(out, "w") as f:
    f.write("\n".join(lines))
print(f"Webapp embarquée : {len(FILES)} fichiers -> {out}")
