# Vendored libraries

Copies of Jack Jansen's ESP-IDF 5 HTTPS server libraries, kept here so the build doesn't depend on hand-patched files in someone's Arduino folder.

| Library | Upstream | Version |
|---|---|---|
| `esp32_idf5_https_server` | github.com/jackjansen/esp32_idf5_https_server @ 067f31f | 1.1.1 |
| `esp32_idf5_https_server_compat` | github.com/jackjansen/esp32_idf5_https_server_compat @ 6e3aa8b | 1.1.2 |

Local changes:

1. `esp32_idf5_https_server/src/HTTPSConnection.cpp`: `esp_tls_cfg_server_session_tickets_init` and `_free` are commented out (fixes Chrome timing out on `/callback`).
2. `esp32_idf5_https_server_compat/library.json`: depends on the library by name, so PlatformIO uses the copy above instead of downloading the unpatched one from GitHub.

The request/header length limits are not patched in the source. `platformio.ini` sets `HTTPS_REQUEST_MAX_REQUEST_LENGTH` and `HTTPS_REQUEST_MAX_HEADER_LENGTH` to 1024 as build flags.
