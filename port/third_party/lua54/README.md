# Lua 5.4.9

- **Upstream:** `https://www.lua.org/ftp/lua-5.4.9.tar.gz`
- **Version:** `5.4.9`
- **Licence:** MIT (Copyright (C) 1994-2025 Lua.org, PUC-Rio)
- **SHA-256 (tarball):** `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6`
- **Usage:** Embedded sandboxed scripting runtime in `port/linux/game/ce_lua.c` (compiled with `-DLUA_COMPAT_5_3`).
  OS, filesystem, dynamic loading, coroutine, and debug C libraries (`liolib.c`, `loslib.c`,
  `loadlib.c`, `lcorolib.c`, `ldblib.c`, `linit.c`, `lua.c`, `luac.c`) are intentionally omitted
  so scripts cannot access the host OS, filesystem, or yield/coroutine escapes and compile cleanly across
  Windows, Linux, Android (`arm64_32`), and WebAssembly (`wasm32`).
