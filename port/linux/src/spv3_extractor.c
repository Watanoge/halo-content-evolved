/*
SPV3_EXTRACTOR.C

Clean-room portable C11 SPV3 distribution extractor & existing-install detector
for OpenCE. Uses posix.h and pthreads across Windows/Linux without OS-specific UI.
*/

#include "spv3_extractor.h"
#include "spv3_inflate.h"
#include "platform.h"
#include "posix.h"
#include "port_config.h"

#include <ctype.h>
#include <stdarg.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
	SPV3_MANIFEST_MAX_BYTES = 1048576,
	SPV3_ZIP_LOCAL_SIG = 0x04034B50UL,
	SPV3_ZIP_CD_SIG = 0x02014B50UL,
	SPV3_ZIP_EOCD_SIG = 0x06054B50UL,
	SPV3_ZIP64_EOCD_SIG = 0x06064B50UL,
	SPV3_ZIP64_LOC_SIG = 0x07064B50UL,
	SPV3_ZIP_MAX_CD_BYTES = 16777216UL,
	SPV3_ZIP_METHOD_STORED = 0,
	SPV3_ZIP_METHOD_DEFLATE = 8,
	SPV3_IO_CHUNK = 65536
};

struct spv3_zip_cd_entry
{
	char name[192];
	unsigned short method;
	unsigned long long comp_size;
	unsigned long long uncomp_size;
	unsigned long long lfh_offset;
};

struct spv3_zip_cd
{
	struct spv3_zip_cd_entry *items;
	int count;
};

struct spv3_zip_file_ctx
{
	FILE *in;
	unsigned long long comp_remaining;
	volatile long *cancel_flag;
};

struct spv3_zip_stream
{
	FILE *in;
	FILE *out;
	unsigned long long comp_remaining;
	unsigned long long out_written;
	unsigned long long expected_size;
	unsigned long crc;
	volatile long *cancel_flag;
	pthread_mutex_t *lock;
	unsigned long long *shared_file_done;
	unsigned long long *shared_total_done;
};

struct spv3_stage2_ctx
{
	struct spv3_zip_file_ctx outer_src;
	struct spv3_inflate_reader *outer_z;
	struct spv3_zip_stream *zs;
	unsigned long long inner_comp_remaining;
	int bounded;
	volatile long *cancel_flag;
};

struct spv3_mem_stream
{
	const unsigned char *in_buf;
	unsigned long in_len;
	unsigned long in_pos;
	unsigned char *out_buf;
	unsigned long out_cap;
	unsigned long out_pos;
};

static struct
{
	pthread_mutex_t lock;
	int thread_running;
	volatile long cancel_requested;
	struct spv3_extract_plan plan;
	struct spv3_extract_progress progress;
	char custom_source_dir[512];
} spv3_job = { PTHREAD_MUTEX_INITIALIZER };

static int spv3_stricmp(const char *a, const char *b)
{
	unsigned char ca, cb;

	if (!a && !b) return 0;
	if (!a) return -1;
	if (!b) return 1;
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

static int spv3_strnicmp(const char *a, const char *b, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
	{
		unsigned char ca = (unsigned char)tolower((unsigned char)a[i]);
		unsigned char cb = (unsigned char)tolower((unsigned char)b[i]);
		if (ca != cb)
			return (int)ca - (int)cb;
		if (!a[i] || !b[i])
			break;
	}
	return 0;
}

static unsigned long long spv3_parse_u64(const char *s)
{
	unsigned long long v = 0;

	if (!s)
		return 0;
	while (*s == ' ' || *s == '\t')
		s++;
	while (*s >= '0' && *s <= '9')
	{
		v = v * 10ULL + (unsigned long long)(*s - '0');
		s++;
	}
	return v;
}

static unsigned short read_le16(const unsigned char *p)
{
	return (unsigned short)((unsigned short)p[0] | ((unsigned short)p[1] << 8));
}

static unsigned long read_le32(const unsigned char *p)
{
	return (unsigned long)p[0] | ((unsigned long)p[1] << 8) |
		((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
}

static unsigned long long read_le64(const unsigned char *p)
{
	return (unsigned long long)read_le32(p) | ((unsigned long long)read_le32(p + 4) << 32);
}

static int spv3_fseek64(FILE *f, unsigned long long off, int whence)
{
	return platform_stream_seek64(f, off, whence);
}

static int file_exists_nonempty(const char *path, unsigned long long *out_size)
{
	struct posix_file_information info;
	unsigned long long sz;

	if (out_size)
		*out_size = 0;
	if (!path || !path[0])
		return 0;
	if (posix_stat(path, &info) != 0 || (info.flags & _posix_file_is_directory))
		return 0;
	sz = ((unsigned long long)info.size_high << 32) | (unsigned long long)info.size_low;
	if (sz == 0ULL)
		return 0;
	if (out_size)
		*out_size = sz;
	return 1;
}

static int ends_with_ci(const char *s, const char *suffix)
{
	size_t sl = strlen(s);
	size_t xl = strlen(suffix);

	if (sl < xl)
		return 0;
	return spv3_stricmp(s + (sl - xl), suffix) == 0;
}

static int starts_with_ci(const char *s, const char *prefix)
{
	return spv3_strnicmp(s, prefix, strlen(prefix)) == 0;
}

static void normalize_slashes(char *s, char sep)
{
	size_t i;

	for (i = 0; s[i]; i++)
	{
		if (s[i] == '\\' || s[i] == '/')
			s[i] = sep;
	}
}

static void trim_trailing_seps(char *s)
{
	size_t n = strlen(s);

	while (n > 3 && (s[n - 1] == '\\' || s[n - 1] == '/'))
		s[--n] = 0;
	if (n == 2 && (s[1] == '\\' || s[1] == '/') && s[0] != ':')
		s[--n] = 0;
}

static void ensure_dir_tree(const char *dir)
{
	char partial[512];
	struct posix_file_information info;
	size_t i;

	if (!dir || !dir[0] || strlen(dir) >= sizeof(partial))
		return;
	snprintf(partial, sizeof(partial), "%s", dir);
	normalize_slashes(partial, '/');
	for (i = 1; partial[i]; i++)
	{
		if (partial[i] == '/' && partial[i - 1] != ':')
		{
			partial[i] = '\0';
			if (posix_stat(partial, &info) != 0)
				posix_make_directory(partial);
			partial[i] = '/';
		}
	}
	if (posix_stat(partial, &info) != 0)
		posix_make_directory(partial);
}

static void ensure_parent_dir(const char *file_path)
{
	char parent[512];
	char *f, *b, *sep;

	if (!file_path || strlen(file_path) >= sizeof(parent))
		return;
	snprintf(parent, sizeof(parent), "%s", file_path);
	f = strrchr(parent, '/');
	b = strrchr(parent, '\\');
	sep = f > b ? f : b;
	if (sep && sep > parent)
	{
		*sep = 0;
		ensure_dir_tree(parent);
	}
}

static int query_disk_free(const char *path, unsigned long long *out_free)
{
	posix_ulong fl = 0, fh = 0, tl = 0, th = 0;
	char probe[512];

	if (!out_free || !path || !path[0])
		return 0;
	snprintf(probe, sizeof(probe), "%s", path);
	ensure_dir_tree(probe);
	if (posix_disk_space(probe, &fl, &fh, &tl, &th) != 0)
		return 0;
	*out_free = ((unsigned long long)fh << 32) | (unsigned long long)fl;
	return 1;
}

static int check_existing_spv3_dir(const char *candidate, char *out_maps_dir, unsigned long cap,
	int *out_maps, int *out_res)
{
	char sub[2][512];
	int pass;

	if (out_maps) *out_maps = 0;
	if (out_res) *out_res = 0;
	if (!candidate || !candidate[0] || ends_with_ci(candidate, ".zip"))
		return 0;

	snprintf(sub[0], sizeof(sub[0]), "%s", candidate);
	trim_trailing_seps(sub[0]);
	snprintf(sub[1], sizeof(sub[1]), "%s/maps", sub[0]);
	normalize_slashes(sub[0], '/');
	normalize_slashes(sub[1], '/');

	for (pass = 0; pass < 2; pass++)
	{
		void *dir = posix_directory_open(sub[pass]);
		char entry[256];
		int yelo_count = 0;
		int has_ui = 0;
		int res_count = 0;

		if (!dir)
			continue;
		while (posix_directory_next(dir, entry, (posix_ulong)sizeof(entry)))
		{
			if (ends_with_ci(entry, ".yelo"))
			{
				yelo_count++;
				if (!spv3_stricmp(entry, "ui.yelo"))
					has_ui = 1;
			}
			else if (!spv3_stricmp(entry, "bitmaps.map") ||
				!spv3_stricmp(entry, "sounds.map") ||
				!spv3_stricmp(entry, "loc.map"))
			{
				res_count++;
			}
		}
		posix_directory_close(dir);
		if (yelo_count > 0 && (has_ui || res_count >= 1))
		{
			if (out_maps_dir && cap > 0)
				snprintf(out_maps_dir, (size_t)cap, "%s", sub[pass]);
			if (out_maps) *out_maps = yelo_count;
			if (out_res) *out_res = res_count;
			return 1;
		}
	}
	return 0;
}

static int spv3_zip_file_read_cb(void *ctx, void *buf, unsigned long cap, unsigned long *out_read)
{
	struct spv3_zip_file_ctx *fctx = (struct spv3_zip_file_ctx *)ctx;
	unsigned long want;
	size_t got;

	if (out_read) *out_read = 0;
	if (fctx->cancel_flag && *fctx->cancel_flag)
		return 0;
	if (fctx->comp_remaining == 0ULL)
		return 1;
	want = fctx->comp_remaining < (unsigned long long)cap ? (unsigned long)fctx->comp_remaining : cap;
	got = fread(buf, 1, want, fctx->in);
	fctx->comp_remaining -= (unsigned long long)got;
	if (out_read) *out_read = (unsigned long)got;
	return got > 0 || want == 0;
}

static void spv3_zip_cd_free(struct spv3_zip_cd *cd)
{
	if (!cd)
		return;
	free(cd->items);
	cd->items = NULL;
	cd->count = 0;
}

/* why spv3_zip_cd_open last refused a .zip: shown in the probe's error, and
in debug.txt (a console's copy can fail where a desktop's reads) */
static char spv3_zip_cd_why[160];

static int spv3_zip_cd_fail(const char *format, ...) __attribute__((format(printf, 1, 2)));
static int spv3_zip_cd_fail(const char *format, ...)
{
	va_list arguments;

	va_start(arguments, format);
	vsnprintf(spv3_zip_cd_why, sizeof(spv3_zip_cd_why), format, arguments);
	va_end(arguments);
	platform_log("spv3 zip: %s", spv3_zip_cd_why);
	return 0;
}

static int spv3_zip_cd_open(const char *zip_path, struct spv3_zip_cd *cd)
{
	unsigned long long fsize = 0;
	FILE *f;
	size_t tail_len;
	unsigned char *tail;
	long rel_off;
	unsigned long long eocd_off = 0;
	int found_eocd = 0;
	unsigned long long cd_size = 0;
	unsigned long long cd_offset = 0;
	unsigned char *cd_buf = NULL;
	unsigned long long pos = 0;
	int cap = 0;

	memset(cd, 0, sizeof(*cd));
	spv3_zip_cd_why[0] = 0;
	if (!file_exists_nonempty(zip_path, &fsize) || fsize < 22ULL)
		return spv3_zip_cd_fail("its size could not be read (%llu bytes)", fsize);
	f = platform_fopen64(zip_path, "rb");
	if (!f)
		return spv3_zip_cd_fail("it could not be opened (%llu bytes)", fsize);

	tail_len = fsize < 65557ULL ? (size_t)fsize : 65557U;
	tail = (unsigned char *)malloc(tail_len);
	if (!tail)
	{
		fclose(f);
		return spv3_zip_cd_fail("out of memory for its end (%lu bytes)", (unsigned long)tail_len);
	}
	if (!spv3_fseek64(f, fsize - (unsigned long long)tail_len, SEEK_SET))
	{
		free(tail);
		fclose(f);
		return spv3_zip_cd_fail("seeking to its end failed (offset %llu of %llu)",
			fsize - (unsigned long long)tail_len, fsize);
	}
	if (fread(tail, 1, tail_len, f) != tail_len)
	{
		free(tail);
		fclose(f);
		return spv3_zip_cd_fail("reading its end failed (%llu bytes)", fsize);
	}

	for (rel_off = (long)tail_len - 22; rel_off >= 0; rel_off--)
	{
		if (read_le32(tail + rel_off) == SPV3_ZIP_EOCD_SIG)
		{
			unsigned short cmt_len = read_le16(tail + rel_off + 20);
			if ((unsigned long)rel_off + 22UL + (unsigned long)cmt_len == (unsigned long)tail_len)
			{
				const unsigned char *eocd = tail + rel_off;
				eocd_off = fsize - (unsigned long long)tail_len + (unsigned long long)rel_off;
				cd_size = (unsigned long long)read_le32(eocd + 12);
				cd_offset = (unsigned long long)read_le32(eocd + 16);
				found_eocd = 1;
				break;
			}
		}
	}
	free(tail);
	if (!found_eocd)
	{
		fclose(f);
		return spv3_zip_cd_fail("no end record: an incomplete or cut copy? (%llu bytes)", fsize);
	}

	if (eocd_off >= 20ULL)
	{
		unsigned char loc[20];
		if (spv3_fseek64(f, eocd_off - 20ULL, SEEK_SET) &&
			fread(loc, 1, sizeof(loc), f) == sizeof(loc) &&
			read_le32(loc) == SPV3_ZIP64_LOC_SIG)
		{
			unsigned long long z64_off = read_le64(loc + 8);
			unsigned char z64[56];
			if (z64_off + 56ULL <= eocd_off &&
				spv3_fseek64(f, z64_off, SEEK_SET) &&
				fread(z64, 1, sizeof(z64), f) == sizeof(z64) &&
				read_le32(z64) == SPV3_ZIP64_EOCD_SIG)
			{
				cd_size = read_le64(z64 + 40);
				cd_offset = read_le64(z64 + 48);
			}
		}
	}

	if (cd_size == 0ULL || cd_size > (unsigned long long)SPV3_ZIP_MAX_CD_BYTES ||
		cd_offset + cd_size > fsize)
	{
		fclose(f);
		return spv3_zip_cd_fail("bad directory (%llu bytes at %llu, file %llu)", cd_size, cd_offset, fsize);
	}

	cd_buf = (unsigned char *)malloc((size_t)cd_size);
	if (!cd_buf)
	{
		fclose(f);
		return spv3_zip_cd_fail("out of memory for its directory (%llu bytes)", cd_size);
	}
	if (!spv3_fseek64(f, cd_offset, SEEK_SET) ||
		fread(cd_buf, 1, (size_t)cd_size, f) != (size_t)cd_size)
	{
		free(cd_buf);
		fclose(f);
		return spv3_zip_cd_fail("reading its directory failed (%llu bytes at %llu)", cd_size, cd_offset);
	}
	fclose(f);

	while (pos + 46ULL <= cd_size)
	{
		const unsigned char *rec = cd_buf + (size_t)pos;
		unsigned short method, nlen, xlen, clen;
		unsigned long comp32, uncomp32, lfh32;
		unsigned long long comp64, uncomp64, lfh64;
		struct spv3_zip_cd_entry item;
		size_t copy_n, j;

		if (read_le32(rec) != SPV3_ZIP_CD_SIG)
			break;
		method = read_le16(rec + 10);
		comp32 = read_le32(rec + 20);
		uncomp32 = read_le32(rec + 24);
		nlen = read_le16(rec + 28);
		xlen = read_le16(rec + 30);
		clen = read_le16(rec + 32);
		lfh32 = read_le32(rec + 42);
		if (pos + 46ULL + (unsigned long long)nlen + (unsigned long long)xlen + (unsigned long long)clen > cd_size)
			break;

		comp64 = (unsigned long long)comp32;
		uncomp64 = (unsigned long long)uncomp32;
		lfh64 = (unsigned long long)lfh32;
		if (xlen >= 4)
		{
			const unsigned char *ex = rec + 46 + nlen;
			unsigned short ep = 0;
			while (ep + 4 <= xlen)
			{
				unsigned short tag = read_le16(ex + ep);
				unsigned short esz = read_le16(ex + ep + 2);
				if (ep + 4 + esz > xlen)
					break;
				if (tag == 0x0001U)
				{
					unsigned short zp = ep + 4;
					if (uncomp32 == 0xFFFFFFFFUL && zp + 8 <= ep + 4 + esz)
					{
						uncomp64 = read_le64(ex + zp);
						zp += 8;
					}
					if (comp32 == 0xFFFFFFFFUL && zp + 8 <= ep + 4 + esz)
					{
						comp64 = read_le64(ex + zp);
						zp += 8;
					}
					if (lfh32 == 0xFFFFFFFFUL && zp + 8 <= ep + 4 + esz)
						lfh64 = read_le64(ex + zp);
				}
				ep = (unsigned short)(ep + 4 + esz);
			}
		}

		memset(&item, 0, sizeof(item));
		copy_n = nlen < sizeof(item.name) - 1 ? (size_t)nlen : sizeof(item.name) - 1;
		memcpy(item.name, rec + 46, copy_n);
		item.name[copy_n] = 0;
		for (j = 0; item.name[j]; j++)
		{
			if (item.name[j] == '\\')
				item.name[j] = '/';
		}
		item.method = method;
		item.comp_size = comp64;
		item.uncomp_size = uncomp64;
		item.lfh_offset = lfh64;

		if (cd->count >= cap)
		{
			int next_cap = cap ? cap * 2 : 64;
			struct spv3_zip_cd_entry *grown = (struct spv3_zip_cd_entry *)realloc(
				cd->items, (size_t)next_cap * sizeof(*cd->items));
			if (!grown)
			{
				free(cd_buf);
				spv3_zip_cd_free(cd);
				return spv3_zip_cd_fail("out of memory for its entries (%d)", next_cap);
			}
			cd->items = grown;
			cap = next_cap;
		}
		cd->items[cd->count++] = item;
		pos += 46ULL + (unsigned long long)nlen + (unsigned long long)xlen + (unsigned long long)clen;
	}

	free(cd_buf);
	if (cd->count <= 0)
		return spv3_zip_cd_fail("its directory lists nothing (%llu bytes)", cd_size);
	return 1;
}

static const struct spv3_zip_cd_entry *spv3_zip_cd_find(
	const struct spv3_zip_cd *cd,
	const char *leaf_name)
{
	char data_rel[192], slash_data_rel[192], slash_leaf[192];
	int i;

	if (!cd || !leaf_name || !leaf_name[0])
		return NULL;
	snprintf(data_rel, sizeof(data_rel), "data/%s", leaf_name);
	snprintf(slash_data_rel, sizeof(slash_data_rel), "/data/%s", leaf_name);
	snprintf(slash_leaf, sizeof(slash_leaf), "/%s", leaf_name);

	for (i = 0; i < cd->count; i++)
	{
		const char *n = cd->items[i].name;
		if (!spv3_stricmp(n, data_rel) || !spv3_stricmp(n, leaf_name))
			return &cd->items[i];
		if (strlen(n) >= strlen(slash_data_rel) &&
			!spv3_stricmp(n + strlen(n) - strlen(slash_data_rel), slash_data_rel))
			return &cd->items[i];
	}
	for (i = 0; i < cd->count; i++)
	{
		const char *n = cd->items[i].name;
		if (strlen(n) >= strlen(slash_leaf) &&
			!spv3_stricmp(n + strlen(n) - strlen(slash_leaf), slash_leaf))
			return &cd->items[i];
	}
	return NULL;
}

static int spv3_zip_payload_offset(FILE *f, unsigned long long lfh_offset, unsigned long long *out_off)
{
	unsigned char lfh[30];
	unsigned short nlen, xlen;

	if (!spv3_fseek64(f, lfh_offset, SEEK_SET) || fread(lfh, 1, 30, f) != 30)
		return 0;
	if (read_le32(lfh) != SPV3_ZIP_LOCAL_SIG)
		return 0;
	nlen = read_le16(lfh + 26);
	xlen = read_le16(lfh + 28);
	*out_off = lfh_offset + 30ULL + (unsigned long long)nlen + (unsigned long long)xlen;
	return 1;
}

static int spv3_mem_read(void *ctx, void *buf, unsigned long cap, unsigned long *out_read)
{
	struct spv3_mem_stream *m = (struct spv3_mem_stream *)ctx;
	unsigned long avail = m->in_len - m->in_pos;
	unsigned long n = avail < cap ? avail : cap;

	if (n > 0)
	{
		memcpy(buf, m->in_buf + m->in_pos, n);
		m->in_pos += n;
	}
	*out_read = n;
	return 1;
}

static int spv3_mem_write(void *ctx, const void *buf, unsigned long len)
{
	struct spv3_mem_stream *m = (struct spv3_mem_stream *)ctx;

	if (len > m->out_cap - m->out_pos)
		return 0;
	memcpy(m->out_buf + m->out_pos, buf, len);
	m->out_pos += len;
	return 1;
}

static int spv3_zip_read_cb(void *ctx, void *buf, unsigned long cap, unsigned long *out_read)
{
	struct spv3_zip_stream *z = (struct spv3_zip_stream *)ctx;
	size_t got;
	unsigned long want;

	if (z->cancel_flag && *z->cancel_flag)
		return 0;
	if (z->comp_remaining == 0ULL)
	{
		*out_read = 0;
		return 1;
	}
	want = z->comp_remaining < (unsigned long long)cap ? (unsigned long)z->comp_remaining : cap;
	got = fread(buf, 1, want, z->in);
	z->comp_remaining -= (unsigned long long)got;
	*out_read = (unsigned long)got;
	return got > 0 || want == 0;
}

static int spv3_zip_write_cb(void *ctx, const void *buf, unsigned long len)
{
	struct spv3_zip_stream *z = (struct spv3_zip_stream *)ctx;

	if (z->cancel_flag && *z->cancel_flag)
		return 0;
	if (len == 0UL)
		return 1;
	if (fwrite(buf, 1, len, z->out) != len)
		return 0;
	z->crc = spv3_crc32_update(z->crc, buf, len);
	z->out_written += (unsigned long long)len;
	if (z->lock && z->shared_file_done && z->shared_total_done)
	{
		pthread_mutex_lock(z->lock);
		*z->shared_file_done = z->out_written;
		*z->shared_total_done += (unsigned long long)len;
		pthread_mutex_unlock(z->lock);
	}
	return 1;
}

static int extract_xml_tag(const char *start, const char *end, const char *tag, char *out, size_t out_cap)
{
	char open_tok[64], close_tok[64], empty_tok[64];
	const char *p, *q;
	size_t len;

	if (out_cap > 0)
		out[0] = 0;
	snprintf(open_tok, sizeof(open_tok), "<%s>", tag);
	snprintf(close_tok, sizeof(close_tok), "</%s>", tag);
	snprintf(empty_tok, sizeof(empty_tok), "<%s />", tag);

	p = strstr(start, empty_tok);
	if (p && p < end)
		return 1;
	snprintf(empty_tok, sizeof(empty_tok), "<%s/>", tag);
	p = strstr(start, empty_tok);
	if (p && p < end)
		return 1;

	p = strstr(start, open_tok);
	if (!p || p >= end)
		return 0;
	p += strlen(open_tok);
	q = strstr(p, close_tok);
	if (!q || q > end)
		return 0;
	len = (size_t)(q - p);
	if (len >= out_cap)
		len = out_cap - 1;
	memcpy(out, p, len);
	out[len] = 0;
	return 1;
}

static int path_is_safe_rel(const char *p)
{
	if (!p) return 0;
	if (strstr(p, "..") != NULL) return 0;
	if (strchr(p, ':') != NULL) return 0;
	if (p[0] == '/' || p[0] == '\\') return 0;
	return 1;
}

static int classify_spv3_entry(
	const char *entry_path,
	const char *entry_name,
	unsigned char *out_kind,
	char *out_rel_dest,
	size_t out_cap)
{
	char full[256];

	if (!entry_name || !entry_name[0] || !path_is_safe_rel(entry_path) || !path_is_safe_rel(entry_name))
		return 0;
	if (entry_path[0])
		snprintf(full, sizeof(full), "%s/%s", entry_path, entry_name);
	else
		snprintf(full, sizeof(full), "%s", entry_name);
	normalize_slashes(full, '/');

	if (starts_with_ci(full, "maps/") && ends_with_ci(entry_name, ".yelo"))
	{
		*out_kind = SPV3_ENTRY_MAP;
		snprintf(out_rel_dest, out_cap, "%s", entry_name);
		return 1;
	}
	if (!spv3_stricmp(full, "maps/bitmaps.map") ||
		!spv3_stricmp(full, "maps/sounds.map") ||
		!spv3_stricmp(full, "maps/loc.map"))
	{
		*out_kind = SPV3_ENTRY_RESOURCE;
		snprintf(out_rel_dest, out_cap, "%s", entry_name);
		return 1;
	}
	if (!spv3_stricmp(entry_name, "CheApe.map"))
		return 0;
	if (!entry_path[0] && ends_with_ci(entry_name, ".bik"))
	{
		*out_kind = SPV3_ENTRY_BINK;
		snprintf(out_rel_dest, out_cap, "bink/%s", entry_name);
		return 1;
	}
	if (strstr(full, "/.git/") != NULL || starts_with_ci(full, "lua/.git") ||
		strstr(full, "/DEPRECATED/") != NULL)
		return 0;
	if (starts_with_ci(full, "chimera/lua/") && ends_with_ci(entry_name, ".lua"))
	{
		*out_kind = SPV3_ENTRY_LUA;
		snprintf(out_rel_dest, out_cap, "lua/scripts/%s", full + strlen("chimera/lua/"));
		return 1;
	}
	if (starts_with_ci(full, "lua/") && ends_with_ci(entry_name, ".lua"))
	{
		*out_kind = SPV3_ENTRY_LUA;
		snprintf(out_rel_dest, out_cap, "%s", full);
		return 1;
	}
	return 0;
}

static int check_installer_dir(const char *candidate, char *out_data_dir, unsigned long cap)
{
	char probe[512];

	if (!candidate || !candidate[0])
		return 0;
	if (ends_with_ci(candidate, ".zip"))
	{
		struct spv3_zip_cd cd;
		if (spv3_zip_cd_open(candidate, &cd))
		{
			const struct spv3_zip_cd_entry *m = spv3_zip_cd_find(&cd, "manifest.bin");
			int ok = (m != NULL);
			spv3_zip_cd_free(&cd);
			if (ok)
			{
				snprintf(out_data_dir, (size_t)cap, "%s", candidate);
				return 1;
			}
		}
		return 0;
	}
	snprintf(probe, sizeof(probe), "%s/manifest.bin", candidate);
	normalize_slashes(probe, '/');
	if (file_exists_nonempty(probe, NULL))
	{
		snprintf(out_data_dir, (size_t)cap, "%s", candidate);
		normalize_slashes(out_data_dir, '/');
		trim_trailing_seps(out_data_dir);
		return 1;
	}
	snprintf(probe, sizeof(probe), "%s/data/manifest.bin", candidate);
	normalize_slashes(probe, '/');
	if (file_exists_nonempty(probe, NULL))
	{
		snprintf(out_data_dir, (size_t)cap, "%s/data", candidate);
		normalize_slashes(out_data_dir, '/');
		trim_trailing_seps(out_data_dir);
		return 1;
	}
	if (check_existing_spv3_dir(candidate, probe, sizeof(probe), NULL, NULL))
	{
		snprintf(out_data_dir, (size_t)cap, "%s", probe);
		return 1;
	}
	return 0;
}

int spv3_extract_set_source_dir(char const *picked_path)
{
	char resolved[512];

	if (!picked_path || !picked_path[0])
		return 0;
	if (!check_installer_dir(picked_path, resolved, sizeof(resolved)))
		return 0;
	pthread_mutex_lock(&spv3_job.lock);
	snprintf(spv3_job.custom_source_dir, sizeof(spv3_job.custom_source_dir), "%s", resolved);
	pthread_mutex_unlock(&spv3_job.lock);
	return 1;
}

void spv3_extract_clear_source_dir(void)
{
	pthread_mutex_lock(&spv3_job.lock);
	spv3_job.custom_source_dir[0] = 0;
	pthread_mutex_unlock(&spv3_job.lock);
}

void spv3_extract_default_dest_dir(char *out_dest_dir, unsigned long cap)
{
	if (!out_dest_dir || cap == 0)
		return;
	platform_translate_path("d:\\spv3_maps", out_dest_dir, cap);
	normalize_slashes(out_dest_dir, '/');
	trim_trailing_seps(out_dest_dir);
}

int spv3_extract_find_installer(char *out_data_dir, unsigned long cap)
{
	char data_spv3[512];
	char custom_copy[512];
	const char *cfg_spv3;
	const char *candidates[6];
	int n = 0, i;

	if (!out_data_dir || cap == 0)
		return 0;
	out_data_dir[0] = 0;

	pthread_mutex_lock(&spv3_job.lock);
	snprintf(custom_copy, sizeof(custom_copy), "%s", spv3_job.custom_source_dir);
	pthread_mutex_unlock(&spv3_job.lock);
	if (custom_copy[0])
		candidates[n++] = custom_copy;

	cfg_spv3 = config_string("paths.spv3");
	if (cfg_spv3 && cfg_spv3[0])
		candidates[n++] = cfg_spv3;

	platform_translate_path("d:\\SPV3", data_spv3, sizeof(data_spv3));
	candidates[n++] = data_spv3;
	candidates[n++] = "SPV3";
	candidates[n++] = "../SPV3";

	for (i = 0; i < n; i++)
	{
		if (check_installer_dir(candidates[i], out_data_dir, cap))
			return 1;
	}
	return 0;
}

struct spv3_zip_mem_ctx
{
	struct spv3_zip_file_ctx src;
	unsigned char *out_buf;
	unsigned long out_cap;
	unsigned long out_pos;
};

static int spv3_zip_mem_read_cb(void *ctx, void *buf, unsigned long cap, unsigned long *out_read)
{
	struct spv3_zip_mem_ctx *m = (struct spv3_zip_mem_ctx *)ctx;
	return spv3_zip_file_read_cb(&m->src, buf, cap, out_read);
}

static int spv3_zip_mem_write_cb(void *ctx, const void *buf, unsigned long len)
{
	struct spv3_zip_mem_ctx *m = (struct spv3_zip_mem_ctx *)ctx;

	if (len > m->out_cap - m->out_pos)
		return 0;
	memcpy(m->out_buf + m->out_pos, buf, len);
	m->out_pos += len;
	return 1;
}

int spv3_extract_probe(
	char const *source_path,
	char const *dest_spv3_dir,
	struct spv3_extract_plan *out_plan)
{
	char resolved_existing[512];
	char manifest_path[512];
	FILE *f;
	unsigned long long mlen64 = 0;
	unsigned char *comp = NULL;
	unsigned char *xml = NULL;
	struct spv3_mem_stream ms;
	struct spv3_zip_cd cd;
	const char *cursor;
	unsigned long long disk_free = 0;
	int ex_maps = 0, ex_res = 0;

	if (!out_plan)
		return 0;
	memset(out_plan, 0, sizeof(*out_plan));
	memset(&cd, 0, sizeof(cd));
	if (!source_path || !source_path[0])
	{
		snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Source path missing");
		return 0;
	}
	snprintf(out_plan->source_data_dir, sizeof(out_plan->source_data_dir), "%s", source_path);
	normalize_slashes(out_plan->source_data_dir, '/');
	trim_trailing_seps(out_plan->source_data_dir);
	if (dest_spv3_dir && dest_spv3_dir[0])
	{
		snprintf(out_plan->dest_spv3_dir, sizeof(out_plan->dest_spv3_dir), "%s", dest_spv3_dir);
		normalize_slashes(out_plan->dest_spv3_dir, '/');
		trim_trailing_seps(out_plan->dest_spv3_dir);
	}

	out_plan->source_is_zip = ends_with_ci(out_plan->source_data_dir, ".zip");
	if (!out_plan->source_is_zip)
	{
		char probe_m[512];
		snprintf(probe_m, sizeof(probe_m), "%s/manifest.bin", out_plan->source_data_dir);
		if (!file_exists_nonempty(probe_m, NULL))
		{
			snprintf(probe_m, sizeof(probe_m), "%s/data/manifest.bin", out_plan->source_data_dir);
			if (file_exists_nonempty(probe_m, NULL))
			{
				snprintf(out_plan->source_data_dir, sizeof(out_plan->source_data_dir), "%s/data", source_path);
				normalize_slashes(out_plan->source_data_dir, '/');
				trim_trailing_seps(out_plan->source_data_dir);
			}
			else if (check_existing_spv3_dir(out_plan->source_data_dir, resolved_existing,
				sizeof(resolved_existing), &ex_maps, &ex_res))
			{
				snprintf(out_plan->source_data_dir, sizeof(out_plan->source_data_dir), "%s", resolved_existing);
				out_plan->valid = 1;
				out_plan->source_is_existing = 1;
				out_plan->entry_count = ex_maps + ex_res;
				out_plan->maps_count = ex_maps;
				out_plan->resources_count = ex_res;
				out_plan->already_present_count = out_plan->entry_count;
				return 1;
			}
		}
	}

	if (!out_plan->dest_spv3_dir[0])
	{
		snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Destination path missing");
		return 0;
	}

	xml = (unsigned char *)malloc(SPV3_MANIFEST_MAX_BYTES);
	if (!xml)
	{
		snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Out of memory reading manifest.bin");
		return 0;
	}

	if (out_plan->source_is_zip)
	{
		const struct spv3_zip_cd_entry *me;
		unsigned long long payload_off = 0;

		if (!spv3_zip_cd_open(out_plan->source_data_dir, &cd))
		{
			spv3_zip_cd_free(&cd);
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message),
				"The .zip could not be read: %s", spv3_zip_cd_why);
			return 0;
		}
		if ((me = spv3_zip_cd_find(&cd, "manifest.bin")) == NULL ||
			me->uncomp_size == 0ULL || me->uncomp_size >= SPV3_MANIFEST_MAX_BYTES)
		{
			int entries = cd.count;

			platform_log("spv3 zip: %d entries, no usable data/manifest.bin", entries);
			spv3_zip_cd_free(&cd);
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message),
				"data/manifest.bin not found inside .zip (%d entries)", entries);
			return 0;
		}
		f = platform_fopen64(out_plan->source_data_dir, "rb");
		if (!f || !spv3_zip_payload_offset(f, me->lfh_offset, &payload_off) ||
			!spv3_fseek64(f, payload_off, SEEK_SET))
		{
			if (f) fclose(f);
			spv3_zip_cd_free(&cd);
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Failed seeking manifest.bin inside .zip");
			return 0;
		}
		comp = (unsigned char *)malloc((size_t)me->comp_size);
		if (!comp)
		{
			fclose(f);
			spv3_zip_cd_free(&cd);
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Out of memory reading manifest.bin");
			return 0;
		}
		if (fread(comp, 1, (size_t)me->comp_size, f) != (size_t)me->comp_size)
		{
			fclose(f);
			free(comp);
			spv3_zip_cd_free(&cd);
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Failed reading manifest.bin from .zip");
			return 0;
		}
		fclose(f);
		if (me->method == SPV3_ZIP_METHOD_STORED)
		{
			mlen64 = me->comp_size;
		}
		else if (me->method == SPV3_ZIP_METHOD_DEFLATE)
		{
			struct spv3_zip_mem_ctx zm;
			unsigned char *inner_comp = (unsigned char *)malloc((size_t)me->uncomp_size);
			if (!inner_comp)
			{
				free(comp);
				spv3_zip_cd_free(&cd);
				free(xml);
				return 0;
			}
			memset(&zm, 0, sizeof(zm));
			f = platform_fopen64(out_plan->source_data_dir, "rb");
			spv3_fseek64(f, payload_off, SEEK_SET);
			zm.src.in = f;
			zm.src.comp_remaining = me->comp_size;
			zm.out_buf = inner_comp;
			zm.out_cap = (unsigned long)me->uncomp_size;
			if (!spv3_inflate_raw_cb(spv3_zip_mem_read_cb, spv3_zip_mem_write_cb, &zm) ||
				zm.out_pos != (unsigned long)me->uncomp_size)
			{
				fclose(f);
				free(inner_comp);
				free(comp);
				spv3_zip_cd_free(&cd);
				free(xml);
				snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Failed inflating manifest.bin from .zip");
				return 0;
			}
			fclose(f);
			free(comp);
			comp = inner_comp;
			mlen64 = me->uncomp_size;
		}
		else
		{
			free(comp);
			spv3_zip_cd_free(&cd);
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Unsupported .zip compression for manifest.bin");
			return 0;
		}
	}
	else
	{
		snprintf(manifest_path, sizeof(manifest_path), "%s/manifest.bin", out_plan->source_data_dir);
		if (!file_exists_nonempty(manifest_path, &mlen64) || mlen64 > 256ULL * 1024ULL)
		{
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message),
				"No SPV3 .yelo install or data/manifest.bin found in folder");
			return 0;
		}
		comp = (unsigned char *)malloc((size_t)mlen64);
		if (!comp)
		{
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Out of memory reading manifest.bin");
			return 0;
		}
		f = platform_fopen64(manifest_path, "rb");
		if (!f || fread(comp, 1, (size_t)mlen64, f) != (size_t)mlen64)
		{
			if (f) fclose(f);
			free(comp);
			free(xml);
			snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Failed to read manifest.bin");
			return 0;
		}
		fclose(f);
	}

	ms.in_buf = comp;
	ms.in_len = (unsigned long)mlen64;
	ms.in_pos = 0;
	ms.out_buf = xml;
	ms.out_cap = SPV3_MANIFEST_MAX_BYTES - 1;
	ms.out_pos = 0;
	if (!spv3_inflate_raw_cb(spv3_mem_read, spv3_mem_write, &ms))
	{
		spv3_zip_cd_free(&cd);
		free(comp);
		free(xml);
		snprintf(out_plan->error_message, sizeof(out_plan->error_message), "Failed to decompress manifest.bin");
		return 0;
	}
	xml[ms.out_pos] = 0;
	free(comp);

	cursor = (const char *)xml;
	while ((cursor = strstr(cursor, "<Package>")) != NULL)
	{
		const char *pkg_end = strstr(cursor, "</Package>");
		const char *ent_start, *ent_end;
		char pkg_name[96], pkg_size_s[32], ent_name[128], ent_path[128], ent_size_s[32], rel_dest[160];
		unsigned char kind = 0;

		if (!pkg_end)
			break;
		out_plan->total_packages_in_manifest++;
		ent_start = strstr(cursor, "<Entry>");
		ent_end = ent_start ? strstr(ent_start, "</Entry>") : NULL;
		if (ent_start && ent_end && ent_end < pkg_end &&
			extract_xml_tag(cursor, ent_start, "Name", pkg_name, sizeof(pkg_name)) &&
			extract_xml_tag(ent_start, ent_end, "Name", ent_name, sizeof(ent_name)))
		{
			extract_xml_tag(cursor, ent_start, "Size", pkg_size_s, sizeof(pkg_size_s));
			extract_xml_tag(ent_start, ent_end, "Path", ent_path, sizeof(ent_path));
			extract_xml_tag(ent_start, ent_end, "Size", ent_size_s, sizeof(ent_size_s));
			if (classify_spv3_entry(ent_path, ent_name, &kind, rel_dest, sizeof(rel_dest)))
			{
				if (out_plan->entry_count < SPV3_MAX_PLAN_ENTRIES)
				{
					struct spv3_extract_entry *e = &out_plan->entries[out_plan->entry_count++];
					char src_bin[512], dst_file[512];
					unsigned long long have_sz = 0;

					snprintf(e->uuid_bin, sizeof(e->uuid_bin), "%s", pkg_name);
					snprintf(e->rel_dest, sizeof(e->rel_dest), "%s", rel_dest);
					e->compressed_size = spv3_parse_u64(pkg_size_s);
					e->expected_size = spv3_parse_u64(ent_size_s);
					e->kind = kind;

					if (kind == SPV3_ENTRY_MAP) out_plan->maps_count++;
					else if (kind == SPV3_ENTRY_RESOURCE) out_plan->resources_count++;
					else if (kind == SPV3_ENTRY_BINK) out_plan->bink_count++;
					else out_plan->lua_count++;

					if (out_plan->source_is_zip)
					{
						const struct spv3_zip_cd_entry *ze = spv3_zip_cd_find(&cd, e->uuid_bin);
						if (!ze || (ze->method != SPV3_ZIP_METHOD_STORED && ze->method != SPV3_ZIP_METHOD_DEFLATE))
							out_plan->missing_bins = 1;
						else
						{
							e->zip_lfh_offset = ze->lfh_offset;
							e->zip_comp_size = ze->comp_size;
							e->zip_uncomp_size = ze->uncomp_size;
							e->zip_method = ze->method;
						}
					}
					else
					{
						snprintf(src_bin, sizeof(src_bin), "%s/%s", out_plan->source_data_dir, e->uuid_bin);
						if (!file_exists_nonempty(src_bin, NULL))
							out_plan->missing_bins = 1;
					}

					snprintf(dst_file, sizeof(dst_file), "%s/%s", out_plan->dest_spv3_dir, e->rel_dest);
					if (file_exists_nonempty(dst_file, &have_sz) && have_sz == e->expected_size)
					{
						e->already_present = 1;
						out_plan->already_present_count++;
					}
					else
					{
						e->already_present = 0;
						out_plan->remaining_count++;
						out_plan->remaining_bytes += e->expected_size;
					}
					out_plan->total_bytes += e->expected_size;
				}
			}
			else
				out_plan->skipped_non_runtime++;
		}
		else
			out_plan->skipped_non_runtime++;
		cursor = pkg_end + strlen("</Package>");
	}

	spv3_zip_cd_free(&cd);
	free(xml);
	if (query_disk_free(out_plan->dest_spv3_dir, &disk_free))
	{
		out_plan->disk_free_bytes = disk_free;
		if (out_plan->remaining_bytes > 0 && disk_free < out_plan->remaining_bytes + 64ULL * 1024ULL * 1024ULL)
			out_plan->insufficient_space = 1;
	}
	if (out_plan->entry_count == 0)
	{
		snprintf(out_plan->error_message, sizeof(out_plan->error_message), "No SPV3 runtime packages found in manifest");
		return 0;
	}
	if (out_plan->missing_bins)
	{
		snprintf(out_plan->error_message, sizeof(out_plan->error_message), "One or more SPV3 .bin archive files are missing");
		return 0;
	}
	out_plan->valid = 1;
	return 1;
}

static void push_log_line(const char *line)
{
	int i;

	pthread_mutex_lock(&spv3_job.lock);
	if (spv3_job.progress.log_count < SPV3_LOG_LINES)
		snprintf(spv3_job.progress.log_lines[spv3_job.progress.log_count++], 128, "%s", line);
	else
	{
		for (i = 0; i < SPV3_LOG_LINES - 1; i++)
			memcpy(spv3_job.progress.log_lines[i], spv3_job.progress.log_lines[i + 1], 128);
		snprintf(spv3_job.progress.log_lines[SPV3_LOG_LINES - 1], 128, "%s", line);
	}
	pthread_mutex_unlock(&spv3_job.lock);
}

static void format_size_short(unsigned long long bytes, char *out, size_t cap)
{
	if (bytes >= 1073741824ULL)
		snprintf(out, cap, "%.2f GB", (double)bytes / 1073741824.0);
	else if (bytes >= 1048576ULL)
		snprintf(out, cap, "%.1f MB", (double)bytes / 1048576.0);
	else
		snprintf(out, cap, "%llu KB", (unsigned long long)((bytes + 1023ULL) / 1024ULL));
}

static int spv3_stage1_pull_exact(struct spv3_stage2_ctx *s2, unsigned char *dst, unsigned long want)
{
	unsigned long total = 0;

	while (total < want)
	{
		unsigned long got = 0;
		unsigned long need = want - total;
		int ok;

		if (s2->cancel_flag && *s2->cancel_flag)
			return 0;
		ok = s2->outer_z ?
			spv3_inflate_reader_read(s2->outer_z, dst + total, need, &got) :
			spv3_zip_file_read_cb(&s2->outer_src, dst + total, need, &got);
		if (!ok || got == 0)
			return 0;
		total += got;
	}
	return 1;
}

static int spv3_stage1_skip(struct spv3_stage2_ctx *s2, unsigned long skip)
{
	unsigned char scratch[512];

	while (skip > 0)
	{
		unsigned long chunk = skip < sizeof(scratch) ? skip : (unsigned long)sizeof(scratch);
		if (!spv3_stage1_pull_exact(s2, scratch, chunk))
			return 0;
		skip -= chunk;
	}
	return 1;
}

static int spv3_stage2_read_cb(void *ctx, void *buf, unsigned long cap, unsigned long *out_read)
{
	struct spv3_stage2_ctx *s2 = (struct spv3_stage2_ctx *)ctx;
	unsigned long want, got = 0;
	int ok;

	if (out_read) *out_read = 0;
	if (s2->cancel_flag && *s2->cancel_flag)
		return 0;
	if (s2->bounded && s2->inner_comp_remaining == 0ULL)
		return 1;
	want = cap;
	if (s2->bounded && s2->inner_comp_remaining < (unsigned long long)want)
		want = (unsigned long)s2->inner_comp_remaining;
	ok = s2->outer_z ?
		spv3_inflate_reader_read(s2->outer_z, buf, want, &got) :
		spv3_zip_file_read_cb(&s2->outer_src, buf, want, &got);
	if (!ok)
		return 0;
	if (s2->bounded)
		s2->inner_comp_remaining -= (unsigned long long)got;
	if (out_read) *out_read = got;
	return 1;
}

static int spv3_stage2_write_cb(void *ctx, const void *buf, unsigned long len)
{
	struct spv3_stage2_ctx *s2 = (struct spv3_stage2_ctx *)ctx;
	return spv3_zip_write_cb(s2->zs, buf, len);
}

static int spv3_extract_one_entry_from_zip(struct spv3_extract_plan const *plan, struct spv3_extract_entry const *e,
	const char *dst_path, const char *part_path)
{
	FILE *in = NULL, *out = NULL;
	unsigned long long outer_payload_off = 0;
	struct spv3_stage2_ctx s2;
	unsigned char lfh[30];
	unsigned short method, flags, name_len, extra_len;
	unsigned long zip_crc, comp_sz, uncomp_sz;
	struct spv3_zip_stream zs;
	int ok = 0;

	in = platform_fopen64(plan->source_data_dir, "rb");
	if (!in || !spv3_zip_payload_offset(in, e->zip_lfh_offset, &outer_payload_off) ||
		!spv3_fseek64(in, outer_payload_off, SEEK_SET))
	{
		if (in) fclose(in);
		return 0;
	}

	memset(&s2, 0, sizeof(s2));
	s2.outer_src.in = in;
	s2.outer_src.comp_remaining = e->zip_comp_size;
	s2.outer_src.cancel_flag = &spv3_job.cancel_requested;
	s2.cancel_flag = &spv3_job.cancel_requested;
	if (e->zip_method == SPV3_ZIP_METHOD_DEFLATE)
	{
		s2.outer_z = spv3_inflate_reader_open(spv3_zip_file_read_cb, &s2.outer_src);
		if (!s2.outer_z)
		{
			fclose(in);
			return 0;
		}
	}

	if (!spv3_stage1_pull_exact(&s2, lfh, 30) || read_le32(lfh) != SPV3_ZIP_LOCAL_SIG)
	{
		spv3_inflate_reader_close(s2.outer_z);
		fclose(in);
		return 0;
	}
	flags = read_le16(lfh + 6);
	method = read_le16(lfh + 8);
	zip_crc = read_le32(lfh + 14);
	comp_sz = read_le32(lfh + 18);
	uncomp_sz = read_le32(lfh + 22);
	name_len = read_le16(lfh + 26);
	extra_len = read_le16(lfh + 28);
	if (!spv3_stage1_skip(&s2, (unsigned long)name_len + (unsigned long)extra_len))
	{
		spv3_inflate_reader_close(s2.outer_z);
		fclose(in);
		return 0;
	}
	if ((flags & 0x08U) == 0 && comp_sz != 0UL)
	{
		s2.bounded = 1;
		s2.inner_comp_remaining = (unsigned long long)comp_sz;
	}

	out = platform_fopen64(part_path, "wb");
	if (!out)
	{
		spv3_inflate_reader_close(s2.outer_z);
		fclose(in);
		return 0;
	}

	memset(&zs, 0, sizeof(zs));
	zs.out = out;
	zs.expected_size = e->expected_size;
	zs.crc = spv3_crc32_update(0UL, NULL, 0UL);
	zs.cancel_flag = &spv3_job.cancel_requested;
	zs.lock = &spv3_job.lock;
	zs.shared_file_done = &spv3_job.progress.file_bytes_done;
	zs.shared_total_done = &spv3_job.progress.bytes_done;
	s2.zs = &zs;

	if (method == SPV3_ZIP_METHOD_STORED)
	{
		unsigned char buf[SPV3_IO_CHUNK];
		unsigned long long left = e->expected_size;
		ok = 1;
		while (left > 0)
		{
			unsigned long want = left < sizeof(buf) ? (unsigned long)left : (unsigned long)sizeof(buf);
			unsigned long got = 0;
			if (!spv3_stage2_read_cb(&s2, buf, want, &got) || got == 0 ||
				!spv3_zip_write_cb(&zs, buf, got))
			{
				ok = 0;
				break;
			}
			left -= (unsigned long long)got;
		}
	}
	else if (method == SPV3_ZIP_METHOD_DEFLATE)
		ok = spv3_inflate_raw_cb(spv3_stage2_read_cb, spv3_stage2_write_cb, &s2);

	spv3_inflate_reader_close(s2.outer_z);
	fclose(in);
	fclose(out);

	if (!ok || spv3_job.cancel_requested ||
		zs.out_written != e->expected_size ||
		((flags & 0x08U) == 0 && uncomp_sz != 0UL && zs.out_written != (unsigned long long)uncomp_sz) ||
		((flags & 0x08U) == 0 && zip_crc != 0UL && zs.crc != zip_crc))
	{
		remove(part_path);
		return 0;
	}

	remove(dst_path);
	if (rename(part_path, dst_path) != 0)
	{
		remove(part_path);
		return 0;
	}
	return 1;
}

static int spv3_extract_one_entry(struct spv3_extract_plan const *plan, struct spv3_extract_entry const *e)
{
	char src_path[512], dst_path[512], part_path[528];
	FILE *in = NULL, *out = NULL;
	unsigned char lfh[30];
	unsigned short method, flags, name_len, extra_len;
	unsigned long zip_crc, comp_sz, uncomp_sz;
	unsigned long long file_size = 0, payload_off;
	struct spv3_zip_stream zs;
	int ok = 0;
	char sz_txt[32], log_line[128];

	snprintf(dst_path, sizeof(dst_path), "%s/%s", plan->dest_spv3_dir, e->rel_dest);
	snprintf(part_path, sizeof(part_path), "%s.part", dst_path);

	ensure_parent_dir(dst_path);
	if (plan->source_is_zip)
	{
		if (!spv3_extract_one_entry_from_zip(plan, e, dst_path, part_path))
			return 0;
		format_size_short(e->expected_size, sz_txt, sizeof(sz_txt));
		snprintf(log_line, sizeof(log_line), "[OK] %-26.26s %8s CRC-32 OK", e->rel_dest, sz_txt);
		push_log_line(log_line);
		return 1;
	}

	snprintf(src_path, sizeof(src_path), "%s/%s", plan->source_data_dir, e->uuid_bin);
	if (!file_exists_nonempty(src_path, &file_size) || file_size < 30ULL)
		return 0;
	in = platform_fopen64(src_path, "rb");
	if (!in)
		return 0;
	if (fread(lfh, 1, 30, in) != 30 || read_le32(lfh) != SPV3_ZIP_LOCAL_SIG)
	{
		fclose(in);
		return 0;
	}
	flags = read_le16(lfh + 6);
	method = read_le16(lfh + 8);
	zip_crc = read_le32(lfh + 14);
	comp_sz = read_le32(lfh + 18);
	uncomp_sz = read_le32(lfh + 22);
	name_len = read_le16(lfh + 26);
	extra_len = read_le16(lfh + 28);
	payload_off = 30ULL + (unsigned long long)name_len + (unsigned long long)extra_len;
	if (payload_off > file_size || !spv3_fseek64(in, payload_off, SEEK_SET))
	{
		fclose(in);
		return 0;
	}
	out = platform_fopen64(part_path, "wb");
	if (!out)
	{
		fclose(in);
		return 0;
	}

	memset(&zs, 0, sizeof(zs));
	zs.in = in;
	zs.out = out;
	zs.comp_remaining = (flags & 0x08U) || comp_sz == 0UL ? (file_size - payload_off) : (unsigned long long)comp_sz;
	zs.expected_size = e->expected_size;
	zs.crc = spv3_crc32_update(0UL, NULL, 0UL);
	zs.cancel_flag = &spv3_job.cancel_requested;
	zs.lock = &spv3_job.lock;
	zs.shared_file_done = &spv3_job.progress.file_bytes_done;
	zs.shared_total_done = &spv3_job.progress.bytes_done;

	if (method == SPV3_ZIP_METHOD_STORED)
	{
		unsigned char buf[SPV3_IO_CHUNK];
		unsigned long long left = e->expected_size;
		ok = 1;
		while (left > 0)
		{
			size_t want = left < sizeof(buf) ? (size_t)left : sizeof(buf);
			size_t got;
			if (spv3_job.cancel_requested) { ok = 0; break; }
			got = fread(buf, 1, want, in);
			if (got != want || !spv3_zip_write_cb(&zs, buf, (unsigned long)got))
			{
				ok = 0;
				break;
			}
			left -= (unsigned long long)got;
		}
	}
	else if (method == SPV3_ZIP_METHOD_DEFLATE)
		ok = spv3_inflate_raw_cb(spv3_zip_read_cb, spv3_zip_write_cb, &zs);

	fclose(in);
	fclose(out);

	if (!ok || spv3_job.cancel_requested ||
		zs.out_written != e->expected_size ||
		((flags & 0x08U) == 0 && uncomp_sz != 0UL && zs.out_written != (unsigned long long)uncomp_sz) ||
		((flags & 0x08U) == 0 && zip_crc != 0UL && zs.crc != zip_crc))
	{
		remove(part_path);
		return 0;
	}
	remove(dst_path);
	if (rename(part_path, dst_path) != 0)
	{
		remove(part_path);
		return 0;
	}
	format_size_short(e->expected_size, sz_txt, sizeof(sz_txt));
	snprintf(log_line, sizeof(log_line), "[OK] %-26.26s %8s CRC-32 OK", e->rel_dest, sz_txt);
	push_log_line(log_line);
	return 1;
}

static void spv3_write_installed_stamp(struct spv3_extract_plan const *plan)
{
	char stamp_path[512];
	FILE *f;

	snprintf(stamp_path, sizeof(stamp_path), "%s/spv3_installed.txt", plan->dest_spv3_dir);
	f = platform_fopen64(stamp_path, "w");
	if (f)
	{
		fprintf(f, "SPV3 extracted=%d maps=%d resources=%d bink=%d lua=%d\n",
			plan->entry_count, plan->maps_count, plan->resources_count, plan->bink_count, plan->lua_count);
		fclose(f);
	}
}

static void *spv3_worker_thread(void *param)
{
	int i;
	struct spv3_extract_plan plan;
	(void)param;

	pthread_mutex_lock(&spv3_job.lock);
	plan = spv3_job.plan;
	pthread_mutex_unlock(&spv3_job.lock);

	for (i = 0; i < plan.entry_count; i++)
	{
		struct spv3_extract_entry const *e = &plan.entries[i];

		if (spv3_job.cancel_requested)
		{
			pthread_mutex_lock(&spv3_job.lock);
			spv3_job.progress.state = SPV3_EXTRACT_CANCELLED;
			snprintf(spv3_job.progress.current_status, sizeof(spv3_job.progress.current_status),
				"Cancelled (completed files preserved)");
			spv3_job.thread_running = 0;
			pthread_mutex_unlock(&spv3_job.lock);
			return NULL;
		}
		if (e->already_present)
			continue;

		pthread_mutex_lock(&spv3_job.lock);
		snprintf(spv3_job.progress.current_file, sizeof(spv3_job.progress.current_file), "%s", e->rel_dest);
		snprintf(spv3_job.progress.current_status, sizeof(spv3_job.progress.current_status), "INFLATING + CRC-32...");
		spv3_job.progress.file_bytes_done = 0;
		spv3_job.progress.file_bytes_total = e->expected_size;
		pthread_mutex_unlock(&spv3_job.lock);

		if (!spv3_extract_one_entry(&plan, e))
		{
			pthread_mutex_lock(&spv3_job.lock);
			if (spv3_job.cancel_requested)
			{
				spv3_job.progress.state = SPV3_EXTRACT_CANCELLED;
				snprintf(spv3_job.progress.current_status, sizeof(spv3_job.progress.current_status),
					"Cancelled (completed files preserved)");
			}
			else
			{
				spv3_job.progress.state = SPV3_EXTRACT_ERROR;
				snprintf(spv3_job.progress.error_message, sizeof(spv3_job.progress.error_message),
					"Failed inflating or verifying %s", e->rel_dest);
			}
			spv3_job.thread_running = 0;
			pthread_mutex_unlock(&spv3_job.lock);
			return NULL;
		}

		pthread_mutex_lock(&spv3_job.lock);
		spv3_job.progress.files_done++;
		pthread_mutex_unlock(&spv3_job.lock);
	}

	spv3_write_installed_stamp(&plan);
	config_write("paths.spv3", plan.dest_spv3_dir);

	pthread_mutex_lock(&spv3_job.lock);
	spv3_job.progress.state = SPV3_EXTRACT_DONE;
	spv3_job.progress.current_file[0] = 0;
	snprintf(spv3_job.progress.current_status, sizeof(spv3_job.progress.current_status),
		"COMPLETE - %d FILES VERIFIED", spv3_job.progress.files_done);
	spv3_job.thread_running = 0;
	pthread_mutex_unlock(&spv3_job.lock);
	return NULL;
}

int spv3_extract_start(struct spv3_extract_plan const *plan)
{
	pthread_t thread;

	if (!plan || !plan->valid || plan->insufficient_space)
		return 0;

	if (plan->source_is_existing)
	{
		config_write("paths.spv3", plan->source_data_dir);
		pthread_mutex_lock(&spv3_job.lock);
		memset(&spv3_job.progress, 0, sizeof(spv3_job.progress));
		spv3_job.progress.state = SPV3_EXTRACT_DONE;
		snprintf(spv3_job.progress.source_data_dir, sizeof(spv3_job.progress.source_data_dir), "%s", plan->source_data_dir);
		snprintf(spv3_job.progress.dest_spv3_dir, sizeof(spv3_job.progress.dest_spv3_dir), "%s", plan->source_data_dir);
		spv3_job.progress.files_total = plan->entry_count;
		spv3_job.progress.files_done = plan->entry_count;
		snprintf(spv3_job.progress.current_status, sizeof(spv3_job.progress.current_status),
			"LINKED EXISTING SPV3 INSTALL (%d MAPS)", plan->maps_count);
		pthread_mutex_unlock(&spv3_job.lock);
		return 1;
	}

	pthread_mutex_lock(&spv3_job.lock);
	if (spv3_job.progress.state == SPV3_EXTRACT_RUNNING || spv3_job.thread_running)
	{
		pthread_mutex_unlock(&spv3_job.lock);
		return 1;
	}
	spv3_job.cancel_requested = 0;
	spv3_job.plan = *plan;
	memset(&spv3_job.progress, 0, sizeof(spv3_job.progress));
	spv3_job.progress.state = SPV3_EXTRACT_RUNNING;
	snprintf(spv3_job.progress.source_data_dir, sizeof(spv3_job.progress.source_data_dir), "%s", plan->source_data_dir);
	snprintf(spv3_job.progress.dest_spv3_dir, sizeof(spv3_job.progress.dest_spv3_dir), "%s", plan->dest_spv3_dir);
	spv3_job.progress.files_total = plan->remaining_count;
	spv3_job.progress.bytes_total = plan->remaining_bytes;

	if (plan->remaining_count == 0)
	{
		spv3_write_installed_stamp(plan);
		config_write("paths.spv3", plan->dest_spv3_dir);
		spv3_job.progress.state = SPV3_EXTRACT_DONE;
		snprintf(spv3_job.progress.current_status, sizeof(spv3_job.progress.current_status),
			"ALL %d FILES ALREADY PRESENT", plan->entry_count);
		pthread_mutex_unlock(&spv3_job.lock);
		return 1;
	}

	spv3_job.thread_running = 1;
	if (pthread_create(&thread, NULL, spv3_worker_thread, NULL) != 0)
	{
		spv3_job.thread_running = 0;
		spv3_job.progress.state = SPV3_EXTRACT_ERROR;
		snprintf(spv3_job.progress.error_message, sizeof(spv3_job.progress.error_message),
			"Failed to start extraction thread");
		pthread_mutex_unlock(&spv3_job.lock);
		return 0;
	}
	pthread_detach(thread);
	pthread_mutex_unlock(&spv3_job.lock);
	return 1;
}

void spv3_extract_poll(struct spv3_extract_progress *out_progress)
{
	if (!out_progress)
		return;
	pthread_mutex_lock(&spv3_job.lock);
	*out_progress = spv3_job.progress;
	pthread_mutex_unlock(&spv3_job.lock);
}

void spv3_extract_cancel(void)
{
	pthread_mutex_lock(&spv3_job.lock);
	spv3_job.cancel_requested = 1;
	pthread_mutex_unlock(&spv3_job.lock);
}

void spv3_extract_reset(void)
{
	pthread_mutex_lock(&spv3_job.lock);
	if (spv3_job.progress.state != SPV3_EXTRACT_RUNNING && !spv3_job.thread_running)
	{
		memset(&spv3_job.progress, 0, sizeof(spv3_job.progress));
		spv3_job.progress.state = SPV3_EXTRACT_IDLE;
	}
	pthread_mutex_unlock(&spv3_job.lock);
}
