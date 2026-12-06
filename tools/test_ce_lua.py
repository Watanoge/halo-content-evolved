"""Tests for OpenCE's Dual Lua 5.4.9 (LUA_COMPAT_5_3) scripting engine
and sandboxed virtual-address Chimera translation layer.

python -m pytest -q tools/test_ce_lua.py
"""

from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
LUA_DIR = ROOT / "port/third_party/lua54"
TEST_TOOL = ROOT / "port/tools/ce_lua_test.c"
CE_LUA_C = ROOT / "port/linux/game/ce_lua.c"
CE_LUA_VMEM_C = ROOT / "port/linux/game/ce_lua_vmem.c"

LUA_SOURCES = (
    "lapi.c", "lcode.c", "lctype.c", "ldebug.c", "ldo.c", "ldump.c",
    "lfunc.c", "lgc.c", "llex.c", "lmem.c", "lobject.c", "lopcodes.c",
    "lparser.c", "lstate.c", "lstring.c", "ltable.c", "ltm.c", "lundump.c",
    "lvm.c", "lzio.c", "lauxlib.c", "lbaselib.c", "lmathlib.c", "lstrlib.c",
    "ltablib.c", "lutf8lib.c",
)


def find_clang():
    for candidate in (shutil.which("clang"), r"C:\Program Files\LLVM\bin\clang.exe"):
        if candidate and Path(candidate).is_file():
            return candidate
    return None


def test_lua54_sandbox_packaging_invariants():
    for forbidden in ("liolib.c", "loslib.c", "loadlib.c", "lcorolib.c", "ldblib.c", "linit.c", "lua.c", "luac.c"):
        assert not (LUA_DIR / forbidden).exists(), f"Forbidden Lua file present: {forbidden}"
    assert (LUA_DIR / "LICENSE").is_file()

    linux_build = (ROOT / "tools/linux_build.py").read_text(encoding="utf-8")
    android_build = (ROOT / "tools/android_build.py").read_text(encoding="utf-8")
    assert "-DLUA_COMPAT_5_3" in linux_build
    assert "LUA_DEFINES" in android_build

    ce_lua_c = CE_LUA_C.read_text(encoding="utf-8")
    assert "luaopen_coroutine" not in ce_lua_c
    assert "luaopen_debug" not in ce_lua_c
    assert "luaopen_io" not in ce_lua_c
    assert "luaopen_os" not in ce_lua_c


def test_ce_lua_standalone_suite(tmp_path):
    clang = find_clang()
    if not clang:
        pytest.skip("clang is required to compile standalone C test harness")

    script_root = tmp_path / "lua"
    cmt_dir = script_root / "CMT"
    cmt_dir.mkdir(parents=True)
    (cmt_dir / "init.lua").write_text("return { ok = 42 }\n", encoding="utf-8")
    (tmp_path / "escape.lua").write_text("return { pwned = true }\n", encoding="utf-8")

    obj_dir = tmp_path / "obj"
    obj_dir.mkdir()
    objs = []

    target_flags = ["--target=i686-pc-windows-msvc", "-D_CRT_SECURE_NO_WARNINGS"] if sys.platform == "win32" else []

    for src_name in LUA_SOURCES:
        obj = obj_dir / f"{src_name}.o"
        cmd = [
            clang, "-c", str(LUA_DIR / src_name), "-o", str(obj),
            "-std=gnu99", "-DLUA_COMPAT_5_3", f"-I{LUA_DIR}", "-w", "-O2", *target_flags,
        ]
        res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        assert res.returncode == 0, f"Lua compile failed ({src_name}):\n{res.stderr}"
        objs.append(str(obj))

    strict_flags = [
        "-std=gnu89", "-D__STRICT_ANSI__", "-DCE_LUA_STANDALONE_TEST",
        "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        f"-I{ROOT}", f"-I{LUA_DIR}", "-O2", *target_flags,
    ]
    for label, src in (("vmem", CE_LUA_VMEM_C), ("ce_lua", CE_LUA_C), ("harness", TEST_TOOL)):
        obj = obj_dir / f"{label}.o"
        cmd = [clang, "-c", str(src), "-o", str(obj), *strict_flags]
        res = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
        assert res.returncode == 0, f"Compile failed ({label}):\n{res.stderr}"
        objs.append(str(obj))

    exe = tmp_path / ("ce_lua_test.exe" if sys.platform == "win32" else "ce_lua_test")
    link_flags = ["-fuse-ld=lld"] if sys.platform == "win32" else ["-lm"]
    res = subprocess.run([clang, *objs, "-o", str(exe), *target_flags, *link_flags],
                         cwd=ROOT, capture_output=True, text=True)
    assert res.returncode == 0, f"Link failed:\n{res.stderr}"

    run_res = subprocess.run([str(exe), str(script_root)], cwd=ROOT, capture_output=True, text=True)
    assert run_res.returncode == 0, f"ce_lua_test failed:\nstdout:\n{run_res.stdout}\nstderr:\n{run_res.stderr}"
    assert "ALL TESTS PASSED" in run_res.stdout
