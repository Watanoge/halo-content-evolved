/* The guests' Lua (Android, macOS and the Switch: port/third_party/lua54, ce_lua.c): their C library
(libguestc.a, musl's C sources alone) has no setjmp or longjmp, which are assembly, and clang's
__builtin_setjmp has no AArch64 lowering, so Lua's errors unwind with lua_port_jmp.c's, musl's
AArch64 ones. Forced into Lua's sources by tools/android_build.py and tools/switch_build.py
(-include). */
#ifndef LUA_PORT_JMP_H
#define LUA_PORT_JMP_H

/* x19 to x30, sp, d8 to d15 */
typedef unsigned long long lua_port_jmpbuf[22];

int lua_port_setjmp(lua_port_jmpbuf buffer) __attribute__((returns_twice));
void lua_port_longjmp(lua_port_jmpbuf buffer, int value) __attribute__((noreturn));

#define luai_jmpbuf lua_port_jmpbuf
#define LUAI_THROW(L, c) lua_port_longjmp((c)->b, 1)
#define LUAI_TRY(L, c, a) if (lua_port_setjmp((c)->b) == 0) { a }

#endif
