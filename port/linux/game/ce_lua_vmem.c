/*
CE_LUA_VMEM.C

Sandboxed virtual-address & struct translation table for Chimera Lua.
Maps Halo PC virtual addresses (tag space 0x40440000, object table 0x401194,
objects 0x50000000, players 0x52000000, known PC globals) cleanly onto
OpenCE's real Xbox-2342 structs without ever casting a Lua integer to a
raw host pointer.
*/

#include "ce_lua_vmem.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef CE_LUA_STANDALONE_TEST
#include "cseries.h"
#include "cache/cache_files.h"
#include "camera/director.h"
#include "devices/devices.h"
#include "game/game.h"
#include "game/players.h"
#include "memory/data.h"
#include "objects/objects.h"
#include "units/units.h"

extern struct data_array *player_data;

void platform_log(char const *format, ...);

/* Verify Xbox-2342 struct offsets assumed by PC-to-Xbox object translation (+0x50 delta). */
typedef char ce_lua_vmem_assert_pos[
	offsetof(struct object_datum, object.position) == 0x0C ? 1 : -1];
typedef char ce_lua_vmem_assert_owner_p[
	offsetof(struct object_datum, object.owner_player_index) == 0x70 ? 1 : -1];
typedef char ce_lua_vmem_assert_owner_o[
	offsetof(struct object_datum, object.owner_object_index) == 0x74 ? 1 : -1];
typedef char ce_lua_vmem_assert_type[
	offsetof(struct object_datum, object.type) == 0x64 ? 1 : -1];
typedef char ce_lua_vmem_assert_actor[
	offsetof(struct unit_datum, unit.actor_index) == 0x1A4 ? 1 : -1];
#endif

#define CE_LUA_VMEM_INVALID_OFFSET 0xFFFFFFFFUL
#define CE_LUA_VMEM_CTRL_BASE      0x006AAACCUL
#define CE_LUA_VMEM_CTRL_STRIDE    0x85CUL
#define CE_LUA_VMEM_SCRIPT_F_BASE  0x00624A24UL
#define CE_LUA_VMEM_DEVGRP_BASE    0x40036C0CUL

enum
{
	CE_LUA_VMEM_OBJ_HEADER_SIZE = 40,
	CE_LUA_VMEM_TAG_ENTRY_SIZE = 32,
	CE_LUA_VMEM_CTRL_PLAYERS = 16,
	CE_LUA_VMEM_CTRL_SLOTS = 14,
	CE_LUA_VMEM_SCRIPT_F_COUNT = 64,
	CE_LUA_VMEM_DEVGRP_STRIDE = 8,
	CE_LUA_VMEM_DEVGRP_COUNT = 256
};

struct ce_lua_vmem_state
{
	int tag_writes_disabled;
	unsigned long checkpoint_generation;
	unsigned long denied_ops;
	unsigned long denied_log_count;
	float player_controls[CE_LUA_VMEM_CTRL_PLAYERS][CE_LUA_VMEM_CTRL_SLOTS];
	float player_throttle[CE_LUA_MAX_VPLAYER_SLOTS][2];
	float script_floats[CE_LUA_VMEM_SCRIPT_F_COUNT];
};

static struct ce_lua_vmem_state g_vmem;
static struct ce_lua_vmem_host const *g_host = NULL;

static void ce_lua_vmem_log_denied(unsigned long vaddr, char const *op, char const *reason)
{
	g_vmem.denied_ops++;
	if (g_vmem.denied_log_count < 16UL)
	{
		g_vmem.denied_log_count++;
#ifndef CE_LUA_STANDALONE_TEST
		platform_log("[ce_lua_vmem] blocked %s at 0x%08lX (%s)", op, vaddr, reason);
#else
		(void)vaddr;
		(void)op;
		(void)reason;
#endif
	}
}

static int ce_lua_vmem_finite_f32(float v)
{
	return (v == v) && (v - v == 0.0f);
}

/* ---------- default live OpenCE host backend */

#ifndef CE_LUA_STANDALONE_TEST
static int engine_get_tag_space(
	unsigned char **base_bytes,
	unsigned long *size_bytes,
	unsigned long *host_base_u32,
	unsigned long *scenario_tag_index,
	unsigned long *checksum,
	long *tag_count,
	long *header_tag_count)
{
	void *tag_base = NULL;
	unsigned long tag_size = 0;
	unsigned long scen_idx = 0;
	unsigned long csum = 0;
	void *tag_inst = NULL;
	long count = 0;
	long hdr_count = 0;

	if (!cache_files_port_tag_space(&tag_base, &tag_size, &scen_idx, &csum, &tag_inst, &count))
		return 0;
	if (!tag_base)
		return 0;
	{
		struct
		{
			void *tag_instances;
			long scenario_tag_index;
			unsigned long checksum;
			long tag_count;
		} const *hdr = (void const *)tag_base;
		hdr_count = hdr->tag_count;
	}
	if (base_bytes) *base_bytes = (unsigned char *)tag_base;
	if (size_bytes) *size_bytes = tag_size;
	if (host_base_u32) *host_base_u32 = (unsigned long)(size_t)tag_base;
	if (scenario_tag_index) *scenario_tag_index = scen_idx;
	if (checksum) *checksum = csum;
	if (tag_count) *tag_count = count;
	if (header_tag_count) *header_tag_count = hdr_count;
	return 1;
}

static int engine_get_tag_entry(long index, struct ce_lua_vmem_tag_view *out_view)
{
	void *tag_base = NULL;
	unsigned long tag_size = 0;
	void *tag_inst_ptr = NULL;
	long tag_count = 0;
	struct
	{
		long group_tag;
		long parent_group_tags[2];
		long tag_index;
		char *name;
		void *base_address;
		unsigned long unused[2];
	} const *entries;
	unsigned char const *base_u8;
	size_t base_addr;

	if (!out_view || index < 0)
		return 0;
	if (!cache_files_port_tag_space(&tag_base, &tag_size, NULL, NULL, &tag_inst_ptr, &tag_count))
		return 0;
	if (!tag_base || !tag_inst_ptr || index >= tag_count)
		return 0;

	entries = (void const *)tag_inst_ptr;
	base_u8 = (unsigned char const *)tag_base;
	base_addr = (size_t)base_u8;

	out_view->group_tag = (unsigned long)entries[index].group_tag;
	out_view->parent_group_tags[0] = (unsigned long)entries[index].parent_group_tags[0];
	out_view->parent_group_tags[1] = (unsigned long)entries[index].parent_group_tags[1];
	out_view->tag_index = entries[index].tag_index;
	out_view->name = entries[index].name ? entries[index].name : "";
	out_view->name_cache_offset = CE_LUA_VMEM_INVALID_OFFSET;
	out_view->data_cache_offset = CE_LUA_VMEM_INVALID_OFFSET;

	if (entries[index].name)
	{
		size_t np = (size_t)entries[index].name;
		if (np >= base_addr && np - base_addr < (size_t)tag_size)
			out_view->name_cache_offset = (unsigned long)(np - base_addr);
	}
	if (entries[index].base_address)
	{
		size_t dp = (size_t)entries[index].base_address;
		if (dp >= base_addr && dp - base_addr < (size_t)tag_size)
			out_view->data_cache_offset = (unsigned long)(dp - base_addr);
	}
	return 1;
}

static long engine_get_object_table_capacity(void)
{
	if (!object_header_data || !object_header_data->valid)
		return 0;
	if (object_header_data->count > CE_LUA_MAX_VOBJ_SLOTS)
		return CE_LUA_MAX_VOBJ_SLOTS;
	return (long)object_header_data->count;
}

static int engine_get_object_slot(long slot, struct ce_lua_vmem_object_view *out_view)
{
	struct object_header_datum const *hdrs;
	long cap;

	if (!out_view || slot < 0 || !object_header_data || !object_header_data->valid || !object_header_data->data)
		return 0;
	cap = (long)object_header_data->count;
	if (cap > CE_LUA_MAX_VOBJ_SLOTS)
		cap = CE_LUA_MAX_VOBJ_SLOTS;
	if (slot >= cap || slot >= (long)object_header_data->maximum_count)
		return 0;

	hdrs = (struct object_header_datum const *)object_header_data->data;
	out_view->salt = (unsigned short)hdrs[slot].identifier;
	out_view->flags = (unsigned char)hdrs[slot].flags;
	out_view->type = (unsigned char)hdrs[slot].type;
	out_view->cluster_index = hdrs[slot].cluster_index;
	out_view->data_size = (unsigned short)hdrs[slot].data_size;
	out_view->datum_bytes = (hdrs[slot].identifier != 0 && hdrs[slot].datum)
		? (unsigned char *)hdrs[slot].datum : NULL;
	return 1;
}

static long engine_get_player_capacity(void)
{
	if (!player_data || !player_data->valid)
		return 0;
	if (player_data->count > CE_LUA_MAX_VPLAYER_SLOTS)
		return CE_LUA_MAX_VPLAYER_SLOTS;
	return (long)player_data->count;
}

static int engine_get_player_slot(long slot, struct ce_lua_vmem_player_view *out_view)
{
	struct player_datum const *p;
	long i;

	if (!out_view || slot < 0 || !player_data || !player_data->valid || !player_data->data)
		return 0;
	if (slot >= (long)player_data->count || slot >= (long)player_data->maximum_count)
		return 0;
	p = &((struct player_datum const *)player_data->data)[slot];
	if (p->identifier == 0 || p->quit_out_of_game)
		return 0;

	memset(out_view, 0, sizeof(*out_view));
	out_view->salt = (unsigned short)p->identifier;
	out_view->local_player_index = p->local_player_index;
	for (i = 0; i < 12; i++)
		out_view->name_utf16[i] = (unsigned short)p->name[i];
	out_view->team_index = p->team_index;
	out_view->action_object_index = p->action_object_index;
	out_view->respawn_timer = p->respawn_timer;
	out_view->respawn_penalty = p->respawn_penalty;
	out_view->unit_index = p->unit_index;
	out_view->dead_unit_index = p->dead_unit_index;
	out_view->cluster_index = p->cluster_index;
	out_view->speed_multiplier = p->speed_multiplier;
	out_view->kills = (unsigned short)p->statistics.kills;
	out_view->assists = (unsigned short)p->statistics.assists;
	out_view->deaths = (unsigned short)p->statistics.deaths;
	if (p->unit_index != NONE)
	{
		struct object_datum const *obj = object_try_and_get(p->unit_index);
		if (obj)
		{
			out_view->pos_x = obj->object.position.x;
			out_view->pos_y = obj->object.position.y;
			out_view->pos_z = obj->object.position.z;
		}
	}
	return 1;
}

static int engine_set_player_speed(long slot, float speed)
{
	struct player_datum *p;

	if (!player_data || !player_data->valid || !player_data->data || slot < 0 ||
		slot >= (long)player_data->count || slot >= (long)player_data->maximum_count)
		return 0;
	p = &((struct player_datum *)player_data->data)[slot];
	if (p->identifier == 0 || p->quit_out_of_game)
		return 0;
	if (!ce_lua_vmem_finite_f32(speed) || speed < 0.0f || speed > 10.0f)
		return 0;
	p->speed_multiplier = speed;
	return 1;
}

static short engine_get_difficulty(void)
{
	return game_difficulty_level_get();
}

static short engine_get_camera_mode(void)
{
	director_perspective p = director_get_perspective(0);
	return (p == _director_perspective_third_person || p == _director_perspective_scripted) ? 1 : 0;
}

static long engine_get_ticks(void)
{
	return game_time_get();
}

static float engine_get_device_group_position(short group_index)
{
	if (!device_groups_data || !device_groups_data->valid ||
		group_index < 0 || group_index >= device_groups_data->count ||
		!datum_try_and_get(device_groups_data, group_index))
	{
		return 0.0f;
	}
	return device_group_get_value(group_index);
}

static int engine_set_device_group_position(short group_index, float value)
{
	if (!ce_lua_vmem_finite_f32(value))
		return 0;
	if (!device_groups_data || !device_groups_data->valid ||
		group_index < 0 || group_index >= device_groups_data->count ||
		!datum_try_and_get(device_groups_data, group_index))
	{
		return 0;
	}
	return device_group_set_desired_value(group_index, value) ? 1 : 0;
}

static struct ce_lua_vmem_host const g_engine_host =
{
	engine_get_tag_space,
	engine_get_tag_entry,
	engine_get_object_table_capacity,
	engine_get_object_slot,
	engine_get_player_capacity,
	engine_get_player_slot,
	engine_set_player_speed,
	engine_get_difficulty,
	engine_get_camera_mode,
	engine_get_ticks,
	engine_get_device_group_position,
	engine_set_device_group_position
};
#endif

static struct ce_lua_vmem_host const *vmem_host(void)
{
	if (g_host)
		return g_host;
#ifndef CE_LUA_STANDALONE_TEST
	return &g_engine_host;
#else
	return NULL;
#endif
}

/* ---------- little-endian serialization helpers */

static void write_le16(unsigned char *dst, unsigned short v)
{
	dst[0] = (unsigned char)(v & 0xFFU);
	dst[1] = (unsigned char)((v >> 8) & 0xFFU);
}

static void write_le32(unsigned char *dst, unsigned long v)
{
	dst[0] = (unsigned char)(v & 0xFFUL);
	dst[1] = (unsigned char)((v >> 8) & 0xFFUL);
	dst[2] = (unsigned char)((v >> 16) & 0xFFUL);
	dst[3] = (unsigned char)((v >> 24) & 0xFFUL);
}

static unsigned long read_le32(unsigned char const *src)
{
	return (unsigned long)src[0] |
		((unsigned long)src[1] << 8) |
		((unsigned long)src[2] << 16) |
		((unsigned long)src[3] << 24);
}

static void write_f32_le(unsigned char *dst, float f)
{
	unsigned long bits = 0;
	memcpy(&bits, &f, 4);
	write_le32(dst, bits);
}

static float read_f32_le(unsigned char const *src)
{
	unsigned long bits = read_le32(src);
	float f = 0.0f;
	memcpy(&f, &bits, 4);
	return f;
}

/* ---------- public lifecycle & lookups */

void ce_lua_vmem_set_host(struct ce_lua_vmem_host const *host)
{
	g_host = host;
}

void ce_lua_vmem_reset_for_map(int disable_tag_writes)
{
	g_vmem.tag_writes_disabled = disable_tag_writes ? 1 : 0;
	g_vmem.denied_log_count = 0;
	memset(g_vmem.player_controls, 0, sizeof(g_vmem.player_controls));
	memset(g_vmem.player_throttle, 0, sizeof(g_vmem.player_throttle));
	memset(g_vmem.script_floats, 0, sizeof(g_vmem.script_floats));
}

void ce_lua_vmem_note_checkpoint(void)
{
	g_vmem.checkpoint_generation++;
}

void ce_lua_vmem_set_digital_forward_throttle(long player_slot, float value)
{
	if (player_slot >= 0 && player_slot < CE_LUA_VMEM_CTRL_PLAYERS && ce_lua_vmem_finite_f32(value))
		g_vmem.player_controls[player_slot][2] = value;
}

float ce_lua_vmem_get_digital_forward_throttle(long player_slot)
{
	if (player_slot >= 0 && player_slot < CE_LUA_VMEM_CTRL_PLAYERS)
		return g_vmem.player_controls[player_slot][2];
	return 0.0f;
}

long ce_lua_vmem_get_ticks(void)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	return (h && h->get_ticks) ? h->get_ticks() : 0L;
}

unsigned long ce_lua_vmem_get_denied_ops(void)
{
	return g_vmem.denied_ops;
}

void ce_lua_vmem_reset_stats(void)
{
	g_vmem.denied_ops = 0;
	g_vmem.denied_log_count = 0;
}

unsigned long ce_lua_vmem_get_tag_vaddr(long tag_index)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	struct ce_lua_vmem_tag_view view;
	long tag_count = 0;
	long header_tag_count = 0;
	long slot;

	if (!h || !h->get_tag_space || !h->get_tag_entry || tag_index == -1L)
		return 0;
	if (!h->get_tag_space(NULL, NULL, NULL, NULL, NULL, &tag_count, &header_tag_count))
		return 0;
	if (header_tag_count <= 0)
		header_tag_count = tag_count;

	slot = tag_index & 0xFFFFL;
	if (slot < 0 || slot >= header_tag_count || slot >= tag_count)
		return 0;
	if (!h->get_tag_entry(slot, &view))
		return 0;
	if ((tag_index & 0xFFFF0000L) != 0 && view.tag_index != tag_index)
		return 0;
	return CE_LUA_VADDR_TAG_TABLE_BASE + (unsigned long)slot * CE_LUA_VMEM_TAG_ENTRY_SIZE;
}

unsigned long ce_lua_vmem_get_object_vaddr(long object_handle)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	struct ce_lua_vmem_object_view ov;
	long cap;
	long slot;
	unsigned short req_salt;

	if (!h || !h->get_object_table_capacity || !h->get_object_slot || object_handle == -1L)
		return 0;
	cap = h->get_object_table_capacity();
	slot = object_handle & 0xFFFFL;
	if (slot < 0 || slot >= cap || slot >= CE_LUA_MAX_VOBJ_SLOTS)
		return 0;
	if (!h->get_object_slot(slot, &ov) || ov.salt == 0 || !ov.datum_bytes)
		return 0;
	req_salt = (unsigned short)(((unsigned long)object_handle >> 16) & 0xFFFFUL);
	if (req_salt != 0 && req_salt != ov.salt)
		return 0;
	return CE_LUA_VADDR_OBJ_BASE + (unsigned long)slot * CE_LUA_VADDR_OBJ_STRIDE;
}

unsigned long ce_lua_vmem_get_player_vaddr(long player_slot_or_handle)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	struct ce_lua_vmem_player_view pv;
	long cap;
	long slot;
	unsigned short req_salt;

	if (!h || !h->get_player_capacity || !h->get_player_slot || player_slot_or_handle < 0)
	{
		if (player_slot_or_handle == -1L)
			return 0;
	}
	if (!h || !h->get_player_capacity || !h->get_player_slot)
		return 0;
	cap = h->get_player_capacity();
	slot = player_slot_or_handle & 0xFFFFL;
	if (slot < 0 || slot >= cap || slot >= CE_LUA_MAX_VPLAYER_SLOTS)
		return 0;
	if (!h->get_player_slot(slot, &pv))
		return 0;
	req_salt = (unsigned short)(((unsigned long)player_slot_or_handle >> 16) & 0xFFFFUL);
	if (req_salt != 0 && req_salt != pv.salt)
		return 0;
	return CE_LUA_VADDR_PLAYER_BASE + (unsigned long)slot * CE_LUA_VADDR_PLAYER_STRIDE;
}

/* ---------- virtual region read helpers */

static int vmem_read_tag_space(unsigned long offset, size_t size, unsigned char *out_buf)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	unsigned char *base_bytes = NULL;
	unsigned long tag_size = 0;
	unsigned long host_base_u32 = 0;
	unsigned long scenario_tag_index = 0;
	unsigned long checksum = 0;
	long tag_count = 0;
	long header_tag_count = 0;
	unsigned long table_end;

	if (!h || !h->get_tag_space || !h->get_tag_entry)
		return 0;
	if (!h->get_tag_space(&base_bytes, &tag_size, &host_base_u32,
		&scenario_tag_index, &checksum, &tag_count, &header_tag_count))
		return 0;
	if (size == 0 || offset > tag_size || size > tag_size - offset)
		return 0;

	if (header_tag_count <= 0)
		header_tag_count = tag_count;
	if (header_tag_count > tag_count)
		header_tag_count = tag_count;
	table_end = CE_LUA_VMEM_OBJ_HEADER_SIZE + (unsigned long)header_tag_count * CE_LUA_VMEM_TAG_ENTRY_SIZE;

	/* Header + tag instance table: synthesize 32-bit Halo PC pointers even on 64-bit/relocated hosts.
	   Bound to header_tag_count (the map's own tag table) so menu_tags appended outside the cache
	   never shadow the tag string pool or tag data sitting immediately after table_end. */
	if (offset < table_end && offset + size <= table_end)
	{
		unsigned char synth[CE_LUA_VMEM_OBJ_HEADER_SIZE];
		if (offset + size <= CE_LUA_VMEM_OBJ_HEADER_SIZE)
		{
			memset(synth, 0, sizeof(synth));
			write_le32(synth + 0x00, CE_LUA_VADDR_TAG_TABLE_BASE);
			write_le32(synth + 0x04, scenario_tag_index);
			write_le32(synth + 0x08, checksum);
			write_le32(synth + 0x0C, (unsigned long)header_tag_count);
			write_le32(synth + 0x24, 0x74616773UL); /* 'tags' */
			memcpy(out_buf, synth + offset, size);
			return 1;
		}
		if (offset >= CE_LUA_VMEM_OBJ_HEADER_SIZE)
		{
			unsigned long rel = offset - CE_LUA_VMEM_OBJ_HEADER_SIZE;
			long slot = (long)(rel / CE_LUA_VMEM_TAG_ENTRY_SIZE);
			unsigned long in_entry = rel % CE_LUA_VMEM_TAG_ENTRY_SIZE;
			struct ce_lua_vmem_tag_view tv;
			unsigned char entry_buf[CE_LUA_VMEM_TAG_ENTRY_SIZE];
			unsigned long name_vaddr;
			unsigned long data_vaddr;

			if (in_entry + size > CE_LUA_VMEM_TAG_ENTRY_SIZE)
				return 0;
			if (!h->get_tag_entry(slot, &tv))
				return 0;
			memset(entry_buf, 0, sizeof(entry_buf));
			write_le32(entry_buf + 0x00, tv.group_tag);
			write_le32(entry_buf + 0x04, tv.parent_group_tags[0]);
			write_le32(entry_buf + 0x08, tv.parent_group_tags[1]);
			write_le32(entry_buf + 0x0C, (unsigned long)tv.tag_index);
			name_vaddr = (tv.name_cache_offset != CE_LUA_VMEM_INVALID_OFFSET)
				? (CE_LUA_VADDR_TAG_BASE + tv.name_cache_offset)
				: (CE_LUA_VADDR_TAG_NAME_BASE + (unsigned long)slot * CE_LUA_VADDR_TAG_NAME_STRIDE);
			data_vaddr = (tv.data_cache_offset != CE_LUA_VMEM_INVALID_OFFSET)
				? (CE_LUA_VADDR_TAG_BASE + tv.data_cache_offset)
				: 0UL;
			write_le32(entry_buf + 0x10, name_vaddr);
			write_le32(entry_buf + 0x14, data_vaddr);
			memcpy(out_buf, entry_buf + in_entry, size);
			return 1;
		}
		return 0;
	}

	if (!base_bytes || offset < table_end)
		return 0;

	memcpy(out_buf, base_bytes + offset, size);
	/* Translate relocated tag-cache pointers on aligned 4-byte reads into 0x40440000 space. */
	if (size == 4 && (offset & 3UL) == 0 && host_base_u32 != 0 && host_base_u32 != CE_LUA_VADDR_TAG_BASE)
	{
		unsigned long raw = read_le32(out_buf);
		if (raw >= host_base_u32 && raw - host_base_u32 < tag_size)
		{
			write_le32(out_buf, CE_LUA_VADDR_TAG_BASE + (raw - host_base_u32));
		}
	}
	return 1;
}

static int vmem_read_tag_name_table(unsigned long vaddr, size_t size, unsigned char *out_buf)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	struct ce_lua_vmem_tag_view tv;
	long tag_count = 0;
	unsigned long rel = vaddr - CE_LUA_VADDR_TAG_NAME_BASE;
	long slot = (long)(rel / CE_LUA_VADDR_TAG_NAME_STRIDE);
	unsigned long ch_off = rel % CE_LUA_VADDR_TAG_NAME_STRIDE;
	size_t nlen;
	size_t i;

	if (!h || !h->get_tag_space || !h->get_tag_entry)
		return 0;
	if (!h->get_tag_space(NULL, NULL, NULL, NULL, NULL, &tag_count, NULL))
		return 0;
	if (slot < 0 || slot >= tag_count || ch_off + size > CE_LUA_VADDR_TAG_NAME_STRIDE)
		return 0;
	if (!h->get_tag_entry(slot, &tv) || !tv.name)
		return 0;
	nlen = strlen(tv.name);
	if (nlen >= CE_LUA_VADDR_TAG_NAME_STRIDE)
		nlen = CE_LUA_VADDR_TAG_NAME_STRIDE - 1;
	for (i = 0; i < size; i++)
	{
		size_t idx = ch_off + i;
		out_buf[i] = (idx < nlen && idx < CE_LUA_VADDR_TAG_NAME_STRIDE - 1) ? (unsigned char)tv.name[idx] : 0;
	}
	return 1;
}

static int vmem_read_object_table_struct(unsigned long vaddr, size_t size, unsigned char *out_buf)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	long cap = 0;

	if (!h || !h->get_object_table_capacity || !h->get_object_slot)
		return 0;
	cap = h->get_object_table_capacity();

	if (vaddr == CE_LUA_VADDR_OBJ_TABLE_PTR && size == 4)
	{
		write_le32(out_buf, CE_LUA_VADDR_OBJ_TABLE_PTR2);
		return 1;
	}
	if (vaddr == CE_LUA_VADDR_OBJ_TABLE_PTR2 && size == 4)
	{
		write_le32(out_buf, CE_LUA_VADDR_OBJ_TABLE_HDR);
		return 1;
	}
	if (vaddr >= CE_LUA_VADDR_OBJ_TABLE_HDR && vaddr + size <= CE_LUA_VADDR_OBJ_TABLE_HDR + 0x40UL)
	{
		unsigned char hdr[0x40];
		unsigned long off = vaddr - CE_LUA_VADDR_OBJ_TABLE_HDR;
		memset(hdr, 0, sizeof(hdr));
		memcpy(hdr, "object", 6);
		write_le16(hdr + 0x20, (unsigned short)cap);
		write_le16(hdr + 0x22, 12);
		hdr[0x24] = 1;
		write_le16(hdr + 0x2E, (unsigned short)cap);
		write_le16(hdr + 0x30, (unsigned short)cap);
		write_le32(hdr + 0x34, CE_LUA_VADDR_OBJ_HEADERS);
		memcpy(out_buf, hdr + off, size);
		return 1;
	}
	if (vaddr >= CE_LUA_VADDR_OBJ_HEADERS &&
		vaddr + size <= CE_LUA_VADDR_OBJ_HEADERS + (unsigned long)CE_LUA_MAX_VOBJ_SLOTS * 12UL)
	{
		unsigned long rel = vaddr - CE_LUA_VADDR_OBJ_HEADERS;
		long slot = (long)(rel / 12UL);
		unsigned long in_elem = rel % 12UL;
		struct ce_lua_vmem_object_view ov;
		unsigned char elem[12];
		unsigned long ovaddr = 0;

		if (in_elem + size > 12UL || slot >= cap)
			return 0;
		if (!h->get_object_slot(slot, &ov))
			return 0;
		memset(elem, 0, sizeof(elem));
		write_le16(elem + 0x00, ov.salt);
		elem[0x02] = ov.flags;
		elem[0x03] = ov.type;
		write_le16(elem + 0x04, (unsigned short)ov.cluster_index);
		write_le16(elem + 0x06, ov.data_size);
		if (ov.salt != 0 && ov.datum_bytes)
			ovaddr = CE_LUA_VADDR_OBJ_BASE + (unsigned long)slot * CE_LUA_VADDR_OBJ_STRIDE;
		write_le32(elem + 0x08, ovaddr);
		memcpy(out_buf, elem + in_elem, size);
		return 1;
	}
	return 0;
}

static int vmem_read_object(unsigned long vaddr, size_t size, unsigned char *out_buf)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	struct ce_lua_vmem_object_view ov;
	unsigned long rel = vaddr - CE_LUA_VADDR_OBJ_BASE;
	long slot = (long)(rel / CE_LUA_VADDR_OBJ_STRIDE);
	unsigned long pc_off = rel % CE_LUA_VADDR_OBJ_STRIDE;

	if (!h || !h->get_object_table_capacity || !h->get_object_slot)
		return 0;
	if (slot < 0 || slot >= h->get_object_table_capacity())
		return 0;
	if (!h->get_object_slot(slot, &ov) || ov.salt == 0 || !ov.datum_bytes)
		return 0;
	if (pc_off + size > CE_LUA_VADDR_OBJ_STRIDE)
		return 0;

	/* First 0x5C Halo PC bytes: synthesized header mapping onto Xbox-2342 object_datum */
	if (pc_off < 0x5CUL)
	{
		unsigned char hdr[0x5C];
		long ticks = h->get_ticks ? h->get_ticks() : 0;

		if (pc_off + size > 0x5CUL)
			return 0;
		memset(hdr, 0, sizeof(hdr));
		if (ov.data_size >= 0x78U)
		{
			memcpy(hdr + 0x00, ov.datum_bytes + 0x00, 4); /* definition_index */
			memcpy(hdr + 0x10, ov.datum_bytes + 0x04, 4); /* object.flags */
			memcpy(hdr + 0x50, ov.datum_bytes + 0x70, 4); /* object.owner_player_index */
			memcpy(hdr + 0x54, ov.datum_bytes + 0x74, 4); /* object.owner_object_index */
		}
		else if (ov.data_size >= 0x08U)
		{
			memcpy(hdr + 0x00, ov.datum_bytes + 0x00, 4);
			memcpy(hdr + 0x10, ov.datum_bytes + 0x04, 4);
		}
		write_le32(hdr + 0x0C, (unsigned long)ticks);
		memcpy(out_buf, hdr + pc_off, size);
		return 1;
	}

	{
		unsigned long xbox_off = pc_off - 0x50UL;
		if (xbox_off + size > (unsigned long)ov.data_size)
			return 0;
		memcpy(out_buf, ov.datum_bytes + xbox_off, size);
		return 1;
	}
}

static void vmem_build_player_buffer(struct ce_lua_vmem_player_view const *pv, unsigned char *buf)
{
	long i;

	memset(buf, 0, CE_LUA_VADDR_PLAYER_STRIDE);
	write_le16(buf + 0x00, pv->salt);
	write_le16(buf + 0x02, (unsigned short)pv->local_player_index);
	for (i = 0; i < 12; i++)
		write_le16(buf + 0x04 + i * 2, pv->name_utf16[i]);
	write_le32(buf + 0x20, (unsigned long)pv->team_index);
	write_le32(buf + 0x24, (unsigned long)pv->action_object_index);
	write_le32(buf + 0x2C, (unsigned long)pv->respawn_timer);
	write_le32(buf + 0x30, (unsigned long)pv->respawn_penalty);
	write_le32(buf + 0x34, (unsigned long)pv->unit_index);
	write_le32(buf + 0x38, (unsigned long)pv->dead_unit_index);
	write_le16(buf + 0x3C, (unsigned short)pv->cluster_index);
	for (i = 0; i < 12; i++)
		write_le16(buf + 0x48 + i * 2, pv->name_utf16[i]);
	write_f32_le(buf + 0x6C, pv->speed_multiplier);
	write_le16(buf + 0x9C, pv->kills);
	write_le16(buf + 0xA4, pv->assists);
	write_le16(buf + 0xAE, pv->deaths);
	write_f32_le(buf + 0xF8, pv->pos_x);
	write_f32_le(buf + 0xFC, pv->pos_y);
	write_f32_le(buf + 0x100, pv->pos_z);
}

static int vmem_read_player(unsigned long vaddr, size_t size, unsigned char *out_buf)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	struct ce_lua_vmem_player_view pv;
	unsigned long rel = vaddr - CE_LUA_VADDR_PLAYER_BASE;
	long slot = (long)(rel / CE_LUA_VADDR_PLAYER_STRIDE);
	unsigned long off = rel % CE_LUA_VADDR_PLAYER_STRIDE;
	unsigned char pbuf[CE_LUA_VADDR_PLAYER_STRIDE];

	if (!h || !h->get_player_capacity || !h->get_player_slot)
		return 0;
	if (slot < 0 || slot >= h->get_player_capacity() || slot >= CE_LUA_MAX_VPLAYER_SLOTS)
		return 0;
	if (off + size > CE_LUA_VADDR_PLAYER_STRIDE)
		return 0;
	if (!h->get_player_slot(slot, &pv))
		return 0;

	vmem_build_player_buffer(&pv, pbuf);
	write_f32_le(pbuf + 0x140, g_vmem.player_throttle[slot][0]);
	write_f32_le(pbuf + 0x144, g_vmem.player_throttle[slot][1]);
	memcpy(out_buf, pbuf + off, size);
	return 1;
}

static int vmem_resolve_ctrl_slot(unsigned long vaddr, long *out_player, long *out_slot)
{
	long p;

	for (p = 0; p < 4; p++)
	{
		unsigned long stride = (unsigned long)p * CE_LUA_VMEM_CTRL_STRIDE;
		unsigned long base2 = 0x006ABB38UL + stride;

		if (vaddr == 0x006AAACCUL + stride)
		{
			*out_player = p;
			*out_slot = 0;
			return 1;
		}
		if (vaddr == 0x006AAAD0UL + stride)
		{
			*out_player = p;
			*out_slot = 1;
			return 1;
		}
		if (vaddr >= base2 && vaddr <= 0x006ABB64UL + stride && ((vaddr - base2) & 3UL) == 0)
		{
			*out_player = p;
			*out_slot = 2 + (long)((vaddr - base2) / 4UL);
			return 1;
		}
	}
	return 0;
}

static int vmem_read_named_global(unsigned long vaddr, size_t size, unsigned char *out_buf)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	long p;
	long slot;

	if (vaddr == 0x006C7B26UL && size == 2)
	{
		short diff = (h && h->get_difficulty) ? h->get_difficulty() : 1;
		write_le16(out_buf, (unsigned short)diff);
		return 1;
	}
	if (vaddr == 0x00647498UL && size == 2)
	{
		short mode = (h && h->get_camera_mode) ? h->get_camera_mode() : 0;
		write_le16(out_buf, (unsigned short)mode);
		return 1;
	}
	if (vaddr == 0x0018DCC0UL && size == 4)
	{
		write_le32(out_buf, g_vmem.checkpoint_generation);
		return 1;
	}
	if (size == 4 && vmem_resolve_ctrl_slot(vaddr, &p, &slot))
	{
		write_f32_le(out_buf, g_vmem.player_controls[p][slot]);
		return 1;
	}
	if (size == 4 && vaddr >= CE_LUA_VMEM_SCRIPT_F_BASE &&
		vaddr < CE_LUA_VMEM_SCRIPT_F_BASE + (unsigned long)CE_LUA_VMEM_SCRIPT_F_COUNT * 4UL &&
		((vaddr - CE_LUA_VMEM_SCRIPT_F_BASE) & 3UL) == 0)
	{
		long idx = (long)((vaddr - CE_LUA_VMEM_SCRIPT_F_BASE) / 4UL);
		write_f32_le(out_buf, g_vmem.script_floats[idx]);
		return 1;
	}
	if (size == 4 && vaddr >= CE_LUA_VMEM_DEVGRP_BASE &&
		vaddr < CE_LUA_VMEM_DEVGRP_BASE + (unsigned long)CE_LUA_VMEM_DEVGRP_COUNT * CE_LUA_VMEM_DEVGRP_STRIDE &&
		((vaddr - CE_LUA_VMEM_DEVGRP_BASE) % CE_LUA_VMEM_DEVGRP_STRIDE) == 0)
	{
		short grp = (short)((vaddr - CE_LUA_VMEM_DEVGRP_BASE) / CE_LUA_VMEM_DEVGRP_STRIDE);
		float val = (h && h->get_device_group_position) ? h->get_device_group_position(grp) : 0.0f;
		write_f32_le(out_buf, val);
		return 1;
	}
	return 0;
}

static int vmem_read_raw(unsigned long vaddr, size_t size, unsigned char *out_buf)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	unsigned long tag_size = 0;

	if (size == 0 || size > 4 || !out_buf)
		return 0;

	if (vaddr >= CE_LUA_VADDR_TAG_BASE && h && h->get_tag_space &&
		h->get_tag_space(NULL, &tag_size, NULL, NULL, NULL, NULL, NULL) &&
		vaddr - CE_LUA_VADDR_TAG_BASE < tag_size)
	{
		return vmem_read_tag_space(vaddr - CE_LUA_VADDR_TAG_BASE, size, out_buf);
	}
	if (vaddr >= CE_LUA_VADDR_TAG_NAME_BASE &&
		vaddr < CE_LUA_VADDR_TAG_NAME_BASE + 65536UL * CE_LUA_VADDR_TAG_NAME_STRIDE)
	{
		return vmem_read_tag_name_table(vaddr, size, out_buf);
	}
	if (vaddr == CE_LUA_VADDR_OBJ_TABLE_PTR ||
		(vaddr >= CE_LUA_VADDR_OBJ_TABLE_PTR2 && vaddr < CE_LUA_VADDR_OBJ_TABLE_PTR2 + 0x100000UL))
	{
		return vmem_read_object_table_struct(vaddr, size, out_buf);
	}
	if (vaddr >= CE_LUA_VADDR_OBJ_BASE &&
		vaddr < CE_LUA_VADDR_OBJ_BASE + (unsigned long)CE_LUA_MAX_VOBJ_SLOTS * CE_LUA_VADDR_OBJ_STRIDE)
	{
		return vmem_read_object(vaddr, size, out_buf);
	}
	if (vaddr >= CE_LUA_VADDR_PLAYER_BASE &&
		vaddr < CE_LUA_VADDR_PLAYER_BASE + (unsigned long)CE_LUA_MAX_VPLAYER_SLOTS * CE_LUA_VADDR_PLAYER_STRIDE)
	{
		return vmem_read_player(vaddr, size, out_buf);
	}
	return vmem_read_named_global(vaddr, size, out_buf);
}

/* ---------- virtual region write helpers & safety firewall */

static int vmem_ranges_overlap(unsigned long a0, unsigned long asz, unsigned long b0, unsigned long bsz)
{
	return (a0 < b0 + bsz) && (b0 < a0 + asz);
}

static int vmem_write_object(unsigned long vaddr, size_t size, unsigned char const *in_buf, int dry_run)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	struct ce_lua_vmem_object_view ov;
	unsigned long rel = vaddr - CE_LUA_VADDR_OBJ_BASE;
	long slot = (long)(rel / CE_LUA_VADDR_OBJ_STRIDE);
	unsigned long pc_off = rel % CE_LUA_VADDR_OBJ_STRIDE;

	if (!h || !h->get_object_table_capacity || !h->get_object_slot)
		return 0;
	if (slot < 0 || slot >= h->get_object_table_capacity())
		return 0;
	if (!h->get_object_slot(slot, &ov) || ov.salt == 0 || !ov.datum_bytes)
		return 0;
	if (pc_off + size > CE_LUA_VADDR_OBJ_STRIDE)
		return 0;

	if (pc_off < 0x5CUL)
	{
		/* Only object.flags (0x10..0x13) is writable in the synthesized PC prefix */
		if (pc_off >= 0x10UL && pc_off + size <= 0x14UL && ov.data_size >= 0x08U)
		{
			if (!dry_run)
				memcpy(ov.datum_bytes + 0x04 + (pc_off - 0x10UL), in_buf, size);
			return 1;
		}
		return 0;
	}

	{
		unsigned long xoff = pc_off - 0x50UL;
		if (xoff + size > (unsigned long)ov.data_size)
			return 0;

		/* Write firewall: block engine structural, type, link-list, attachment, and node-matrix fields */
#ifndef CE_LUA_STANDALONE_TEST
		if (vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.magic_number), 4UL) ||
			vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.location), sizeof(struct location)) ||
			vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.type),
				sizeof(((struct object_datum *)0)->object.type)) ||
			vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.animation),
				sizeof(struct object_animation_state)) ||
			vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.first_cluster_reference_index),
				(unsigned long)(offsetof(struct object_datum, object.parent_node_index) +
					sizeof(((struct object_datum *)0)->object.parent_node_index) -
					offsetof(struct object_datum, object.first_cluster_reference_index))) ||
			vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.attachment_types),
				sizeof(((struct object_datum *)0)->object.attachment_types)) ||
			vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.attachment_indices),
				sizeof(((struct object_datum *)0)->object.attachment_indices)) ||
			vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.first_widget_index), 8UL) ||
			vmem_ranges_overlap(xoff, size, (unsigned long)offsetof(struct object_datum, object.original_node_orientations),
				sizeof(struct object_header_block_reference) * 3UL))
#else
		if (vmem_ranges_overlap(xoff, size, 0x08UL, 0x04UL) ||
			vmem_ranges_overlap(xoff, size, 0x48UL, 0x08UL) ||
			vmem_ranges_overlap(xoff, size, 0x64UL, 0x02UL) ||
			vmem_ranges_overlap(xoff, size, 0x7CUL, 0x0CUL) ||
			vmem_ranges_overlap(xoff, size, 0xBCUL, 0x15UL) ||
			vmem_ranges_overlap(xoff, size, 0xF4UL, 0x30UL) ||
			vmem_ranges_overlap(xoff, size, 0x198UL, 0x0CUL))
#endif
		{
			return 0;
		}

		/* Require aligned 32-bit finite bounds for vector3d spatial writes (pos, vel, forward, up, ang_vel) */
		if (vmem_ranges_overlap(xoff, size, 0x0CUL, 0x3CUL))
		{
			float f;
			if (size != 4 || (xoff & 3UL) != 0)
				return 0;
			f = read_f32_le(in_buf);
			if (!ce_lua_vmem_finite_f32(f) || fabs((double)f) > 5000.0)
				return 0;
		}
		if (!dry_run)
			memcpy(ov.datum_bytes + xoff, in_buf, size);
		return 1;
	}
}

static int vmem_write_raw_ex(unsigned long vaddr, size_t size, unsigned char const *in_buf, int dry_run)
{
	struct ce_lua_vmem_host const *h = vmem_host();
	unsigned char *tag_base = NULL;
	unsigned long tag_size = 0;
	long tag_count = 0;
	long header_tag_count = 0;

	if (size == 0 || size > 4 || !in_buf || g_vmem.tag_writes_disabled)
		return 0;

	/* Tag data region: never write to header/instance table or on downloaded maps */
	if (vaddr >= CE_LUA_VADDR_TAG_BASE && h && h->get_tag_space &&
		h->get_tag_space(&tag_base, &tag_size, NULL, NULL, NULL, &tag_count, &header_tag_count) &&
		vaddr - CE_LUA_VADDR_TAG_BASE < tag_size)
	{
		unsigned long off = vaddr - CE_LUA_VADDR_TAG_BASE;
		unsigned long table_end;

		if (!tag_base)
			return 0;
		if (tag_count < 0)
			tag_count = 0;
		if (header_tag_count <= 0)
			header_tag_count = tag_count;
		if (header_tag_count > tag_count)
			header_tag_count = tag_count;
		table_end = CE_LUA_VMEM_OBJ_HEADER_SIZE + (unsigned long)header_tag_count * CE_LUA_VMEM_TAG_ENTRY_SIZE;
		if (off < table_end || off > tag_size || size > tag_size - off)
			return 0;
		if (!dry_run)
			memcpy(tag_base + off, in_buf, size);
		return 1;
	}

	if (vaddr >= CE_LUA_VADDR_OBJ_BASE &&
		vaddr < CE_LUA_VADDR_OBJ_BASE + (unsigned long)CE_LUA_MAX_VOBJ_SLOTS * CE_LUA_VADDR_OBJ_STRIDE)
	{
		return vmem_write_object(vaddr, size, in_buf, dry_run);
	}

	if (vaddr >= CE_LUA_VADDR_PLAYER_BASE &&
		vaddr < CE_LUA_VADDR_PLAYER_BASE + (unsigned long)CE_LUA_MAX_VPLAYER_SLOTS * CE_LUA_VADDR_PLAYER_STRIDE)
	{
		unsigned long rel = vaddr - CE_LUA_VADDR_PLAYER_BASE;
		long slot = (long)(rel / CE_LUA_VADDR_PLAYER_STRIDE);
		unsigned long off = rel % CE_LUA_VADDR_PLAYER_STRIDE;

		if (!h || !h->get_player_capacity || slot < 0 || slot >= h->get_player_capacity())
			return 0;
		if (off == 0x6CUL && size == 4 && h->set_player_speed)
			return dry_run ? 1 : h->set_player_speed(slot, read_f32_le(in_buf));
		if ((off == 0x140UL || off == 0x144UL) && size == 4)
		{
			float f = read_f32_le(in_buf);
			if (!ce_lua_vmem_finite_f32(f) || fabs((double)f) > 10.0)
				return 0;
			if (!dry_run)
				g_vmem.player_throttle[slot][(off == 0x140UL) ? 0 : 1] = f;
			return 1;
		}
		return 0;
	}

	{
		long p = 0, cslot = 0;
		if (size == 4 && vmem_resolve_ctrl_slot(vaddr, &p, &cslot))
		{
			float f = read_f32_le(in_buf);
			if (!ce_lua_vmem_finite_f32(f) || fabs((double)f) > 100.0)
				return 0;
			if (!dry_run)
				g_vmem.player_controls[p][cslot] = f;
			return 1;
		}
	}

	if (size == 4 && vaddr >= CE_LUA_VMEM_SCRIPT_F_BASE &&
		vaddr < CE_LUA_VMEM_SCRIPT_F_BASE + (unsigned long)CE_LUA_VMEM_SCRIPT_F_COUNT * 4UL &&
		((vaddr - CE_LUA_VMEM_SCRIPT_F_BASE) & 3UL) == 0)
	{
		long idx = (long)((vaddr - CE_LUA_VMEM_SCRIPT_F_BASE) / 4UL);
		float f = read_f32_le(in_buf);
		if (!ce_lua_vmem_finite_f32(f))
			return 0;
		if (!dry_run)
			g_vmem.script_floats[idx] = f;
		return 1;
	}

	if (size == 4 && vaddr >= CE_LUA_VMEM_DEVGRP_BASE &&
		vaddr < CE_LUA_VMEM_DEVGRP_BASE + (unsigned long)CE_LUA_VMEM_DEVGRP_COUNT * CE_LUA_VMEM_DEVGRP_STRIDE &&
		((vaddr - CE_LUA_VMEM_DEVGRP_BASE) % CE_LUA_VMEM_DEVGRP_STRIDE) == 0)
	{
		short grp = (short)((vaddr - CE_LUA_VMEM_DEVGRP_BASE) / CE_LUA_VMEM_DEVGRP_STRIDE);
		if (h && h->set_device_group_position)
			return dry_run ? ce_lua_vmem_finite_f32(read_f32_le(in_buf)) : h->set_device_group_position(grp, read_f32_le(in_buf));
	}

	return 0;
}

static int vmem_write_raw(unsigned long vaddr, size_t size, unsigned char const *in_buf)
{
	return vmem_write_raw_ex(vaddr, size, in_buf, 0);
}

/* ---------- public typed accessors */

int ce_lua_vmem_read_u8(unsigned long vaddr, unsigned char *out_val)
{
	unsigned char b = 0;
	if (!vmem_read_raw(vaddr, 1, &b))
	{
		ce_lua_vmem_log_denied(vaddr, "read_u8", "unmapped or out of bounds");
		return 0;
	}
	if (out_val) *out_val = b;
	return 1;
}

int ce_lua_vmem_read_i8(unsigned long vaddr, signed char *out_val)
{
	unsigned char b = 0;
	if (!vmem_read_raw(vaddr, 1, &b))
	{
		ce_lua_vmem_log_denied(vaddr, "read_i8", "unmapped or out of bounds");
		return 0;
	}
	if (out_val) *out_val = (signed char)b;
	return 1;
}

int ce_lua_vmem_read_u16(unsigned long vaddr, unsigned short *out_val)
{
	unsigned char buf[2];
	if (!vmem_read_raw(vaddr, 2, buf))
	{
		ce_lua_vmem_log_denied(vaddr, "read_u16", "unmapped or out of bounds");
		return 0;
	}
	if (out_val) *out_val = (unsigned short)buf[0] | ((unsigned short)buf[1] << 8);
	return 1;
}

int ce_lua_vmem_read_i16(unsigned long vaddr, short *out_val)
{
	unsigned short u = 0;
	if (!ce_lua_vmem_read_u16(vaddr, &u))
		return 0;
	if (out_val) *out_val = (short)u;
	return 1;
}

int ce_lua_vmem_read_u32(unsigned long vaddr, unsigned long *out_val)
{
	unsigned char buf[4];
	if (!vmem_read_raw(vaddr, 4, buf))
	{
		ce_lua_vmem_log_denied(vaddr, "read_u32", "unmapped or out of bounds");
		return 0;
	}
	if (out_val) *out_val = read_le32(buf);
	return 1;
}

int ce_lua_vmem_read_i32(unsigned long vaddr, long *out_val)
{
	unsigned long u = 0;
	if (!ce_lua_vmem_read_u32(vaddr, &u))
		return 0;
	if (out_val) *out_val = (long)u;
	return 1;
}

int ce_lua_vmem_read_f32(unsigned long vaddr, float *out_val)
{
	unsigned char buf[4];
	if (!vmem_read_raw(vaddr, 4, buf))
	{
		ce_lua_vmem_log_denied(vaddr, "read_f32", "unmapped or out of bounds");
		return 0;
	}
	if (out_val) *out_val = read_f32_le(buf);
	return 1;
}

int ce_lua_vmem_read_bit(unsigned long vaddr, unsigned int bit, int *out_val)
{
	unsigned long byte_off = (unsigned long)(bit >> 3);
	unsigned long byte_addr;
	unsigned char b = 0;
	if (bit >= 32U || byte_off > 0xFFFFFFFFUL - vaddr)
	{
		ce_lua_vmem_log_denied(vaddr, "read_bit", "unmapped or invalid bit");
		return 0;
	}
	byte_addr = vaddr + byte_off;
	if (!vmem_read_raw(byte_addr, 1, &b))
	{
		ce_lua_vmem_log_denied(vaddr, "read_bit", "unmapped or invalid bit");
		return 0;
	}
	if (out_val) *out_val = (b >> (bit & 7U)) & 1;
	return 1;
}

int ce_lua_vmem_read_string8(unsigned long vaddr, char *buf, size_t buf_size)
{
	size_t i;

	if (!buf || buf_size == 0)
		return 0;
	if (buf_size == 1)
	{
		unsigned char c = 0;
		if (!vmem_read_raw(vaddr, 1, &c))
		{
			ce_lua_vmem_log_denied(vaddr, "read_string8", "unmapped address");
			buf[0] = '\0';
			return 0;
		}
		buf[0] = '\0';
		return 1;
	}
	for (i = 0; i + 1 < buf_size; i++)
	{
		unsigned char c = 0;
		if ((unsigned long)i > 0xFFFFFFFFUL - vaddr || !vmem_read_raw(vaddr + (unsigned long)i, 1, &c))
		{
			if (i == 0)
			{
				ce_lua_vmem_log_denied(vaddr, "read_string8", "unmapped address");
				buf[0] = '\0';
				return 0;
			}
			break;
		}
		if (c == '\0')
			break;
		buf[i] = (char)c;
	}
	buf[i] = '\0';
	return 1;
}

int ce_lua_vmem_write_u8(unsigned long vaddr, unsigned char val)
{
	if (!vmem_write_raw(vaddr, 1, &val))
	{
		ce_lua_vmem_log_denied(vaddr, "write_u8", "read-only or unmapped");
		return 0;
	}
	return 1;
}

int ce_lua_vmem_write_i8(unsigned long vaddr, signed char val)
{
	return ce_lua_vmem_write_u8(vaddr, (unsigned char)val);
}

int ce_lua_vmem_write_u16(unsigned long vaddr, unsigned short val)
{
	unsigned char buf[2];
	write_le16(buf, val);
	if (!vmem_write_raw(vaddr, 2, buf))
	{
		ce_lua_vmem_log_denied(vaddr, "write_u16", "read-only or unmapped");
		return 0;
	}
	return 1;
}

int ce_lua_vmem_write_i16(unsigned long vaddr, short val)
{
	return ce_lua_vmem_write_u16(vaddr, (unsigned short)val);
}

int ce_lua_vmem_write_u32(unsigned long vaddr, unsigned long val)
{
	unsigned char buf[4];
	write_le32(buf, val);
	if (!vmem_write_raw(vaddr, 4, buf))
	{
		ce_lua_vmem_log_denied(vaddr, "write_u32", "read-only or unmapped");
		return 0;
	}
	return 1;
}

int ce_lua_vmem_write_i32(unsigned long vaddr, long val)
{
	return ce_lua_vmem_write_u32(vaddr, (unsigned long)val);
}

int ce_lua_vmem_write_f32(unsigned long vaddr, float val)
{
	unsigned char buf[4];
	if (!ce_lua_vmem_finite_f32(val))
	{
		ce_lua_vmem_log_denied(vaddr, "write_f32", "non-finite float");
		return 0;
	}
	write_f32_le(buf, val);
	if (!vmem_write_raw(vaddr, 4, buf))
	{
		ce_lua_vmem_log_denied(vaddr, "write_f32", "read-only or unmapped");
		return 0;
	}
	return 1;
}

int ce_lua_vmem_write_bit(unsigned long vaddr, unsigned int bit, int val)
{
	unsigned long byte_off = (unsigned long)(bit >> 3);
	unsigned long byte_addr;
	unsigned char b = 0;
	unsigned char mask;

	if (bit >= 32U || byte_off > 0xFFFFFFFFUL - vaddr)
	{
		ce_lua_vmem_log_denied(vaddr, "write_bit", "unmapped or invalid bit");
		return 0;
	}
	byte_addr = vaddr + byte_off;
	if (!vmem_read_raw(byte_addr, 1, &b))
	{
		ce_lua_vmem_log_denied(vaddr, "write_bit", "unmapped or invalid bit");
		return 0;
	}
	mask = (unsigned char)(1U << (bit & 7U));
	if (val)
		b |= mask;
	else
		b &= (unsigned char)~mask;
	if (!vmem_write_raw(byte_addr, 1, &b))
	{
		ce_lua_vmem_log_denied(vaddr, "write_bit", "read-only or unmapped");
		return 0;
	}
	return 1;
}

int ce_lua_vmem_write_string8(unsigned long vaddr, char const *str)
{
	size_t i;
	size_t len;

	if (!str)
		return 0;
	len = strlen(str);
	if (len > 511 || (unsigned long)len > 0xFFFFFFFFUL - vaddr)
	{
		ce_lua_vmem_log_denied(vaddr, "write_string8", "string too long or address overflow");
		return 0;
	}
	for (i = 0; i <= len; i++)
	{
		unsigned char c = (unsigned char)str[i];
		if (!vmem_write_raw_ex(vaddr + (unsigned long)i, 1, &c, 1))
		{
			ce_lua_vmem_log_denied(vaddr + (unsigned long)i, "write_string8", "read-only or unmapped");
			return 0;
		}
	}
	for (i = 0; i <= len; i++)
	{
		unsigned char c = (unsigned char)str[i];
		if (!vmem_write_raw_ex(vaddr + (unsigned long)i, 1, &c, 0))
		{
			ce_lua_vmem_log_denied(vaddr + (unsigned long)i, "write_string8", "read-only or unmapped");
			return 0;
		}
	}
	return 1;
}
