/*
SPV3_VIEWMODELS.C

SPV3-only DOOM Mode (centered viewmodels from doom.bin), Photo Mode
(hidden viewmodel, HUD, and visor), and Cinematic Bars gating.
*/

#include "cseries.h"
#include "interface/hud.h"
#include "interface/ui_widget.h"
#include "items/item_definitions.h"
#include "items/weapon_definitions.h"
#include "main/main.h"
#include "scenario/scenario.h"
#include "launchpad_mode.h"
#include "opensauce_hs.h"
#include "spv3_viewmodels.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern int config_boolean(char const *name);
extern char const *config_string(char const *name);
extern unsigned long config_changes(void);
extern FILE *platform_fopen64(char const *host_path, char const *mode);
extern void platform_translate_data_path(char const *xbox_path, char *host_path, unsigned long host_path_size);
extern int spv3_inflate_raw_cb(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	int (*write_cb)(void *ctx, const void *buf, unsigned long len),
	void *ctx);

enum
{
	SPV3_VM_XML_MAX_BYTES = 262144
};

struct spv3_vm_mem_stream
{
	unsigned char const *in;
	size_t in_len;
	size_t in_pos;
	unsigned char *out;
	size_t out_len;
	size_t out_cap;
};

static int spv3_vm_stricmp(
	char const *a,
	char const *b)
{
	unsigned char ca;
	unsigned char cb;

	if (!a && !b)
		return 0;
	if (!a)
		return -1;
	if (!b)
		return 1;
	while (*a && *b)
	{
		ca = (unsigned char)tolower((unsigned char)*a++);
		cb = (unsigned char)tolower((unsigned char)*b++);
		if (ca != cb)
			return (int)ca - (int)cb;
	}
	return (int)(unsigned char)tolower((unsigned char)*a) -
		(int)(unsigned char)tolower((unsigned char)*b);
}

static char const *spv3_vm_find_tag_ci(
	char const *haystack,
	char const *end,
	char const *needle)
{
	size_t nlen = strlen(needle);
	char const *p;

	if (!haystack || !end || haystack > end)
		return NULL;
	for (p = haystack; (size_t)(end - p) >= nlen; p++)
	{
		size_t i;

		for (i = 0; i < nlen; i++)
		{
			if (tolower((unsigned char)p[i]) != tolower((unsigned char)needle[i]))
				break;
		}
		if (i == nlen)
			return p;
	}
	return NULL;
}

static void spv3_vm_decode_entities(
	char const *src,
	size_t src_len,
	char *dst,
	size_t dst_cap)
{
	size_t i = 0;
	size_t o = 0;

	if (dst_cap == 0)
		return;
	while (i < src_len && o + 1 < dst_cap)
	{
		if (src[i] == '&')
		{
			if (i + 5 <= src_len && strncmp(src + i, "&amp;", 5) == 0)
			{
				dst[o++] = '&';
				i += 5;
				continue;
			}
			if (i + 4 <= src_len && strncmp(src + i, "&lt;", 4) == 0)
			{
				dst[o++] = '<';
				i += 4;
				continue;
			}
			if (i + 4 <= src_len && strncmp(src + i, "&gt;", 4) == 0)
			{
				dst[o++] = '>';
				i += 4;
				continue;
			}
			if (i + 6 <= src_len && strncmp(src + i, "&quot;", 6) == 0)
			{
				dst[o++] = '"';
				i += 6;
				continue;
			}
			if (i + 6 <= src_len && strncmp(src + i, "&apos;", 6) == 0)
			{
				dst[o++] = '\'';
				i += 6;
				continue;
			}
		}
		dst[o++] = src[i++];
	}
	dst[o] = '\0';
}

static boolean spv3_vm_parse_real_element(
	char const *block_start,
	char const *block_end,
	char const *open_tag,
	char const *close_tag,
	real *out_val)
{
	char const *open_p = spv3_vm_find_tag_ci(block_start, block_end, open_tag);
	char const *val_p;
	char const *close_p;
	char buf[48];
	char *end_p = NULL;
	double parsed;
	size_t len;

	if (!open_p)
		return FALSE;
	val_p = open_p + strlen(open_tag);
	close_p = spv3_vm_find_tag_ci(val_p, block_end, close_tag);
	if (!close_p)
		return FALSE;
	while (val_p < close_p && isspace((unsigned char)*val_p))
		val_p++;
	while (close_p > val_p && isspace((unsigned char)close_p[-1]))
		close_p--;
	len = (size_t)(close_p - val_p);
	if (len == 0 || len >= sizeof(buf))
		return FALSE;
	memcpy(buf, val_p, len);
	buf[len] = '\0';
	parsed = strtod(buf, &end_p);
	if (!end_p || end_p == buf || *end_p != '\0')
		return FALSE;
	if (!(parsed == parsed) || parsed > 100.0 || parsed < -100.0)
		return FALSE;
	*out_val = (real)parsed;
	return TRUE;
}

static int spv3_vm_read_cb(
	void *ctx,
	void *buf,
	unsigned long cap,
	unsigned long *out_read)
{
	struct spv3_vm_mem_stream *s = (struct spv3_vm_mem_stream *)ctx;
	size_t avail;
	size_t n;

	if (!s || !buf || !out_read)
		return 0;
	avail = s->in_pos < s->in_len ? s->in_len - s->in_pos : 0;
	n = (size_t)cap < avail ? (size_t)cap : avail;
	if (n > 0)
	{
		memcpy(buf, s->in + s->in_pos, n);
		s->in_pos += n;
	}
	*out_read = (unsigned long)n;
	return 1;
}

static int spv3_vm_write_cb(
	void *ctx,
	const void *buf,
	unsigned long len)
{
	struct spv3_vm_mem_stream *s = (struct spv3_vm_mem_stream *)ctx;

	if (!s)
		return 0;
	if ((size_t)len > SPV3_VM_XML_MAX_BYTES || s->out_len > SPV3_VM_XML_MAX_BYTES - (size_t)len)
		return 0;
	if (s->out_len + (size_t)len + 2 > s->out_cap)
	{
		size_t new_cap = s->out_cap ? s->out_cap * 2 : 16384;
		unsigned char *grown;

		while (new_cap < s->out_len + (size_t)len + 2)
			new_cap *= 2;
		if (new_cap > SPV3_VM_XML_MAX_BYTES + 2)
			new_cap = SPV3_VM_XML_MAX_BYTES + 2;
		grown = (unsigned char *)realloc(s->out, new_cap);
		if (!grown)
			return 0;
		s->out = grown;
		s->out_cap = new_cap;
	}
	if (len > 0)
	{
		memcpy(s->out + s->out_len, buf, (size_t)len);
		s->out_len += (size_t)len;
	}
	return 1;
}

boolean spv3_viewmodels_parse_xml(
	char const *xml_ascii,
	size_t len,
	struct spv3_viewmodel_table *out)
{
	char const *cursor;
	char const *end;

	if (!out)
		return FALSE;
	memset(out, 0, sizeof(*out));
	if (!xml_ascii || len == 0)
		return FALSE;

	cursor = xml_ascii;
	end = xml_ascii + len;

	while (cursor < end && out->count < SPV3_VIEWMODEL_MAX_ENTRIES)
	{
		char const *w_open = spv3_vm_find_tag_ci(cursor, end, "<Weapon>");
		char const *w_close;
		char const *name_open;
		char const *name_close;
		char const *self_empty;
		struct spv3_viewmodel_entry entry;

		if (!w_open)
			break;
		w_open += 8;
		w_close = spv3_vm_find_tag_ci(w_open, end, "</Weapon>");
		if (!w_close)
			break;

		memset(&entry, 0, sizeof(entry));
		self_empty = spv3_vm_find_tag_ci(w_open, w_close, "<Name");
		name_open = spv3_vm_find_tag_ci(w_open, w_close, "<Name>");
		if (name_open)
		{
			name_open += 6;
			name_close = spv3_vm_find_tag_ci(name_open, w_close, "</Name>");
			if (name_close && name_close > name_open)
			{
				spv3_vm_decode_entities(name_open, (size_t)(name_close - name_open),
					entry.name, sizeof(entry.name));
			}
		}
		else if (!self_empty)
		{
			cursor = w_close + 9;
			continue;
		}

		if (spv3_vm_parse_real_element(w_open, w_close, "<I>", "</I>", &entry.i) &&
			spv3_vm_parse_real_element(w_open, w_close, "<J>", "</J>", &entry.j) &&
			spv3_vm_parse_real_element(w_open, w_close, "<K>", "</K>", &entry.k))
		{
			if (entry.name[0])
				out->entries[out->count++] = entry;
		}

		cursor = w_close + 9;
	}

	return out->count > 0;
}

boolean spv3_viewmodels_parse_compressed(
	unsigned char const *data,
	size_t len,
	struct spv3_viewmodel_table *out)
{
	struct spv3_vm_mem_stream s;
	char *ascii = NULL;
	size_t ascii_len = 0;
	size_t i = 0;
	boolean is_utf16le = FALSE;
	boolean ok = FALSE;

	if (!out)
		return FALSE;
	memset(out, 0, sizeof(*out));
	if (!data || len == 0)
		return FALSE;

	memset(&s, 0, sizeof(s));
	s.in = data;
	s.in_len = len;
	if (!spv3_inflate_raw_cb(spv3_vm_read_cb, spv3_vm_write_cb, &s) || !s.out || s.out_len == 0)
	{
		free(s.out);
		return FALSE;
	}

	if (s.out_len >= 2 && s.out[0] == 0xFF && s.out[1] == 0xFE)
	{
		is_utf16le = TRUE;
		i = 2;
	}
	else if (s.out_len >= 4 && s.out[0] == '<' && s.out[1] == 0x00)
	{
		is_utf16le = TRUE;
	}

	if (is_utf16le)
	{
		size_t max_chars = (s.out_len - i) / 2 + 1;

		ascii = (char *)malloc(max_chars);
		if (!ascii)
		{
			free(s.out);
			return FALSE;
		}
		while (i + 1 < s.out_len)
		{
			unsigned short ch = (unsigned short)s.out[i] | ((unsigned short)s.out[i + 1] << 8);
			i += 2;
			if (ch == 0)
				continue;
			if (ch < 0x80)
				ascii[ascii_len++] = (char)ch;
			else
				ascii[ascii_len++] = '?';
		}
		ascii[ascii_len] = '\0';
		ok = spv3_viewmodels_parse_xml(ascii, ascii_len, out);
		free(ascii);
	}
	else
	{
		s.out[s.out_len] = '\0';
		ok = spv3_viewmodels_parse_xml((char const *)s.out, s.out_len, out);
	}

	free(s.out);
	return ok;
}

boolean spv3_viewmodels_lookup(
	struct spv3_viewmodel_table const *table,
	char const *name,
	real *out_i,
	real *out_j,
	real *out_k)
{
	short idx;

	if (!table || !name || !name[0])
		return FALSE;
	for (idx = 0; idx < table->count; idx++)
	{
		if (spv3_vm_stricmp(table->entries[idx].name, name) == 0)
		{
			if (out_i) *out_i = table->entries[idx].i;
			if (out_j) *out_j = table->entries[idx].j;
			if (out_k) *out_k = table->entries[idx].k;
			return TRUE;
		}
	}
	return FALSE;
}

/* ---------- runtime gating & cached doom.bin lookup */

static boolean spv3_vm_is_spv3_context(void)
{
	return launchpad_is_spv3_theme_active() != 0;
}

static void spv3_vm_refresh_flags(
	boolean *out_doom,
	boolean *out_photo,
	boolean *out_hide_bars)
{
	static boolean initialized = FALSE;
	static unsigned long last_changes = 0;
	static boolean cached_doom = FALSE;
	static boolean cached_photo = FALSE;
	static boolean cached_hide_bars = FALSE;
	unsigned long cur_changes = config_changes();

	if (!initialized || last_changes != cur_changes)
	{
		cached_doom = config_boolean("spv3.doom_mode") != 0;
		cached_photo = config_boolean("spv3.photo_mode") != 0;
		cached_hide_bars = config_boolean("spv3.cinematic_bars") == 0;
		last_changes = cur_changes;
		initialized = TRUE;
	}
	if (out_doom) *out_doom = cached_doom;
	if (out_photo) *out_photo = cached_photo;
	if (out_hide_bars) *out_hide_bars = cached_hide_bars;
}

boolean spv3_photo_mode_active(void)
{
	boolean photo = FALSE;

	if (!spv3_vm_is_spv3_context() || main_menu_is_active())
		return FALSE;
	spv3_vm_refresh_flags(NULL, &photo, NULL);
	return photo;
}

boolean spv3_doom_mode_active(void)
{
	boolean doom = FALSE;
	boolean photo = FALSE;

	if (!spv3_vm_is_spv3_context() || main_menu_is_active())
		return FALSE;
	spv3_vm_refresh_flags(&doom, &photo, NULL);
	return doom && !photo;
}

boolean spv3_cinematic_bars_hidden(void)
{
	boolean hide_bars = FALSE;

	if (!spv3_vm_is_spv3_context())
		return FALSE;
	spv3_vm_refresh_flags(NULL, NULL, &hide_bars);
	return hide_bars;
}

static boolean spv3_vm_try_load_file(
	char const *path,
	struct spv3_viewmodel_table *table)
{
	FILE *f;
	long fsize;
	unsigned char *buf;
	size_t got;
	boolean ok;

	if (!path || !path[0])
		return FALSE;
	f = platform_fopen64(path, "rb");
	if (!f)
		return FALSE;
	if (fseek(f, 0, SEEK_END) != 0)
	{
		fclose(f);
		return FALSE;
	}
	fsize = ftell(f);
	if (fsize <= 0 || fsize > SPV3_VM_XML_MAX_BYTES)
	{
		fclose(f);
		return FALSE;
	}
	rewind(f);
	buf = (unsigned char *)malloc((size_t)fsize);
	if (!buf)
	{
		fclose(f);
		return FALSE;
	}
	got = fread(buf, 1, (size_t)fsize, f);
	fclose(f);
	ok = (got == (size_t)fsize) && spv3_viewmodels_parse_compressed(buf, got, table);
	free(buf);
	return ok;
}

static struct spv3_viewmodel_table const *spv3_vm_get_doom_table(void)
{
	static boolean attempted = FALSE;
	static unsigned long attempted_changes = 0UL;
	static boolean loaded = FALSE;
	static struct spv3_viewmodel_table table;
	unsigned long cur_changes = config_changes();

	if (!loaded && (!attempted || attempted_changes != cur_changes))
	{
		char path[512];
		char const *cfg_spv34;

		attempted = TRUE;
		attempted_changes = cur_changes;
		memset(&table, 0, sizeof(table));

		platform_translate_data_path("d:\\spv34_maps\\doom.bin", path, sizeof(path));
		if (spv3_vm_try_load_file(path, &table))
		{
			loaded = TRUE;
			return &table;
		}
		cfg_spv34 = config_string("paths.spv34");
		if (cfg_spv34 && cfg_spv34[0])
		{
			snprintf(path, sizeof(path), "%s/doom.bin", cfg_spv34);
			if (spv3_vm_try_load_file(path, &table))
			{
				loaded = TRUE;
				return &table;
			}
			snprintf(path, sizeof(path), "%s/../doom.bin", cfg_spv34);
			if (spv3_vm_try_load_file(path, &table))
			{
				loaded = TRUE;
				return &table;
			}
		}
		platform_translate_data_path("d:\\doom.bin", path, sizeof(path));
		if (spv3_vm_try_load_file(path, &table))
		{
			loaded = TRUE;
			return &table;
		}
	}

	return loaded ? &table : NULL;
}

boolean spv3_viewmodels_get_offset(
	long weapon_definition_index,
	real_vector3d *out_offset)
{
	struct item_definition const *item_def;
	struct spv3_viewmodel_table const *table;
	char ascii_name[SPV3_VIEWMODEL_NAME_MAX];
	real oi = 0.0f;
	real oj = 0.0f;
	real ok = 0.0f;

	if (!out_offset || !spv3_doom_mode_active() || weapon_definition_index == NONE)
		return FALSE;

	table = spv3_vm_get_doom_table();
	item_def = item_definition_get(weapon_definition_index);
	ascii_name[0] = '\0';
	if (item_def && hud_globals && item_def->item.hud_message_index >= 0)
	{
		wchar_t const *wstr = hud_get_item_string(item_def->item.hud_message_index);

		if (wstr)
		{
			size_t idx;

			for (idx = 0; wstr[idx] && idx + 1 < sizeof(ascii_name); idx++)
			{
				wchar_t ch = wstr[idx];
				ascii_name[idx] = (ch > 0 && ch < 0x80) ? (char)ch : '?';
			}
			ascii_name[idx] = '\0';
		}
	}

	if (table && ascii_name[0] &&
		spv3_viewmodels_lookup(table, ascii_name, &oi, &oj, &ok))
	{
		out_offset->i = oi;
		out_offset->j = oj;
		out_offset->k = ok;
		return TRUE;
	}

	/* Fallback centering offset when doom.bin is absent or omits a new weapon. */
	out_offset->i = -0.015f;
	out_offset->j = -0.045f;
	out_offset->k = -0.012f;
	return TRUE;
}
