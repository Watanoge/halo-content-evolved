/*
CE_LUA_VMEM.H

Sandboxed virtual-address and struct translation table for Chimera Lua
backwards compatibility. Never casts Lua integers to raw host pointers.
*/

#ifndef __CE_LUA_VMEM_H
#define __CE_LUA_VMEM_H
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CE_LUA_VADDR_TAG_BASE        0x40440000UL
#define CE_LUA_VADDR_TAG_TABLE_BASE  0x40440028UL
#define CE_LUA_VADDR_TAG_NAME_BASE   0x46000000UL
#define CE_LUA_VADDR_TAG_NAME_STRIDE 0x100UL
#define CE_LUA_VADDR_OBJ_TABLE_PTR   0x00401194UL
#define CE_LUA_VADDR_OBJ_TABLE_PTR2  0x48000000UL
#define CE_LUA_VADDR_OBJ_TABLE_HDR   0x48000100UL
#define CE_LUA_VADDR_OBJ_HEADERS     0x48000200UL
#define CE_LUA_VADDR_OBJ_BASE        0x50000000UL
#define CE_LUA_VADDR_OBJ_STRIDE      0x2000UL
#define CE_LUA_VADDR_PLAYER_BASE     0x52000000UL
#define CE_LUA_VADDR_PLAYER_STRIDE   0x200UL

enum
{
	CE_LUA_MAX_VOBJ_SLOTS       = 2048,
	CE_LUA_MAX_VPLAYER_SLOTS    = 32
};

struct ce_lua_vmem_tag_view
{
	unsigned long group_tag;
	unsigned long parent_group_tags[2];
	long tag_index;
	char const *name;
	unsigned long name_cache_offset; /* ~0UL if outside tag_cache */
	unsigned long data_cache_offset; /* ~0UL if outside tag_cache */
};

struct ce_lua_vmem_object_view
{
	unsigned short salt;
	unsigned char flags;
	unsigned char type;
	short cluster_index;
	unsigned short data_size;
	unsigned char *datum_bytes;
};

struct ce_lua_vmem_player_view
{
	unsigned short salt;
	short local_player_index;
	unsigned short name_utf16[12];
	long team_index;
	long action_object_index;
	long respawn_timer;
	long respawn_penalty;
	long unit_index;
	long dead_unit_index;
	short cluster_index;
	float speed_multiplier;
	unsigned short kills;
	unsigned short assists;
	unsigned short deaths;
	float pos_x;
	float pos_y;
	float pos_z;
};

struct ce_lua_vmem_host
{
	int (*get_tag_space)(
		unsigned char **base_bytes,
		unsigned long *size_bytes,
		unsigned long *host_base_u32,
		unsigned long *scenario_tag_index,
		unsigned long *checksum,
		long *tag_count,
		long *header_tag_count);
	int (*get_tag_entry)(
		long index,
		struct ce_lua_vmem_tag_view *out_view);
	long (*get_object_table_capacity)(void);
	int (*get_object_slot)(
		long slot,
		struct ce_lua_vmem_object_view *out_view);
	long (*get_player_capacity)(void);
	int (*get_player_slot)(
		long slot,
		struct ce_lua_vmem_player_view *out_view);
	int (*set_player_speed)(
		long slot,
		float speed);
	short (*get_difficulty)(void);
	short (*get_camera_mode)(void);
	long (*get_ticks)(void);
	float (*get_device_group_position)(short group_index);
	int (*set_device_group_position)(short group_index, float value);
};

void ce_lua_vmem_set_host(struct ce_lua_vmem_host const *host);
void ce_lua_vmem_reset_for_map(int disable_tag_writes);
void ce_lua_vmem_note_checkpoint(void);
void ce_lua_vmem_set_digital_forward_throttle(long player_slot, float value);
float ce_lua_vmem_get_digital_forward_throttle(long player_slot);
long ce_lua_vmem_get_ticks(void);

unsigned long ce_lua_vmem_get_denied_ops(void);
void ce_lua_vmem_reset_stats(void);

unsigned long ce_lua_vmem_get_tag_vaddr(long tag_index);
unsigned long ce_lua_vmem_get_object_vaddr(long object_handle);
unsigned long ce_lua_vmem_get_player_vaddr(long player_slot_or_handle);

int ce_lua_vmem_read_u8(unsigned long vaddr, unsigned char *out_val);
int ce_lua_vmem_read_i8(unsigned long vaddr, signed char *out_val);
int ce_lua_vmem_read_u16(unsigned long vaddr, unsigned short *out_val);
int ce_lua_vmem_read_i16(unsigned long vaddr, short *out_val);
int ce_lua_vmem_read_u32(unsigned long vaddr, unsigned long *out_val);
int ce_lua_vmem_read_i32(unsigned long vaddr, long *out_val);
int ce_lua_vmem_read_f32(unsigned long vaddr, float *out_val);
int ce_lua_vmem_read_bit(unsigned long vaddr, unsigned int bit, int *out_val);
int ce_lua_vmem_read_string8(unsigned long vaddr, char *buf, size_t buf_size);

int ce_lua_vmem_write_u8(unsigned long vaddr, unsigned char val);
int ce_lua_vmem_write_i8(unsigned long vaddr, signed char val);
int ce_lua_vmem_write_u16(unsigned long vaddr, unsigned short val);
int ce_lua_vmem_write_i16(unsigned long vaddr, short val);
int ce_lua_vmem_write_u32(unsigned long vaddr, unsigned long val);
int ce_lua_vmem_write_i32(unsigned long vaddr, long val);
int ce_lua_vmem_write_f32(unsigned long vaddr, float val);
int ce_lua_vmem_write_bit(unsigned long vaddr, unsigned int bit, int val);
int ce_lua_vmem_write_string8(unsigned long vaddr, char const *str);

#ifdef __cplusplus
}
#endif

#endif /* __CE_LUA_VMEM_H */
