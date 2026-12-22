"""Allow HTTP/1.0 on pinned ESP-IDF 5.3.2 for legacy LAN browsers."""
import os
from pathlib import Path
path = Path(os.environ["IDF_PATH"]) / "components/esp_http_server/src/httpd_parse.c"
src = path.read_text()
old = "if (!((parser->http_major == 1) && (parser->http_minor == 1))) {"
new = "if (!((parser->http_major == 1) && ((parser->http_minor == 0) || (parser->http_minor == 1)))) {"
if src.count(old) != 1:
    raise SystemExit("ESP-IDF HTTP parser version check changed; review compatibility patch")
path.write_text(src.replace(old, new, 1))
print("HTTP compatibility: HTTP/1.0 + HTTP/1.1, no HTTP/2")
