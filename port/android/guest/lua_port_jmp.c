/*
LUA_PORT_JMP.C

setjmp and longjmp for the guests' Lua (lua_port_jmp.h): musl's AArch64
ones (src/setjmp/aarch64), as naked functions, so that they go through the
guest's assembly conversion as the compiler's own code does. The callee-saved
registers, the stack pointer and the low halves of v8 to v15 are kept; on
macOS not x21 and x22, the guest's memory base and the base rewrite's scratch
register, which no code changes (tools/guest_base_register.py).
*/

#ifdef HALO_MACOS
#define LUA_PORT_SAVE_X21_X22 ""
#define LUA_PORT_LOAD_X21_X22 ""
#else
#define LUA_PORT_SAVE_X21_X22 "stp x21, x22, [x0, #16]\n\t"
#define LUA_PORT_LOAD_X21_X22 "ldp x21, x22, [x0, #16]\n\t"
#endif

#include "lua_port_jmp.h"

__attribute__((naked, returns_twice)) int lua_port_setjmp(lua_port_jmpbuf buffer)
{
	__asm__ volatile(
		"stp x19, x20, [x0, #0]\n\t"
		LUA_PORT_SAVE_X21_X22
		"stp x23, x24, [x0, #32]\n\t"
		"stp x25, x26, [x0, #48]\n\t"
		"stp x27, x28, [x0, #64]\n\t"
		"stp x29, x30, [x0, #80]\n\t"
		"mov x2, sp\n\t"
		"str x2, [x0, #96]\n\t"
		"stp d8, d9, [x0, #104]\n\t"
		"stp d10, d11, [x0, #120]\n\t"
		"stp d12, d13, [x0, #136]\n\t"
		"stp d14, d15, [x0, #152]\n\t"
		"mov x0, #0\n\t"
		"ret");
}

__attribute__((naked, noreturn)) void lua_port_longjmp(lua_port_jmpbuf buffer, int value)
{
	__asm__ volatile(
		"ldp x19, x20, [x0, #0]\n\t"
		LUA_PORT_LOAD_X21_X22
		"ldp x23, x24, [x0, #32]\n\t"
		"ldp x25, x26, [x0, #48]\n\t"
		"ldp x27, x28, [x0, #64]\n\t"
		"ldp x29, x30, [x0, #80]\n\t"
		"ldr x2, [x0, #96]\n\t"
		"mov sp, x2\n\t"
		"ldp d8, d9, [x0, #104]\n\t"
		"ldp d10, d11, [x0, #120]\n\t"
		"ldp d12, d13, [x0, #136]\n\t"
		"ldp d14, d15, [x0, #152]\n\t"
		"cmp w1, #0\n\t"
		"csinc w0, w1, wzr, ne\n\t"
		"br x30");
}
