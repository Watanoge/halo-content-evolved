#include "spv3_inflate.h"
#include "zlib_prefixed.h"

#include <stdlib.h>
#include <string.h>

static int spv3_inflate_stream_with_window(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	int (*write_cb)(void *ctx, const void *buf, unsigned long len),
	void *ctx,
	int window_bits)
{
	unsigned char in_buf[65536];
	unsigned char out_buf[65536];
	z_stream strm;
	int init_rc;
	int eof = 0;

	if (!read_cb || !write_cb)
		return 0;

	memset(&strm, 0, sizeof(strm));
	init_rc = inflateInit2(&strm, window_bits);
	if (init_rc != Z_OK)
		return 0;

	for (;;)
	{
		int rc;

		if (strm.avail_in == 0 && !eof)
		{
			unsigned long got = 0;

			if (!read_cb(ctx, in_buf, sizeof(in_buf), &got))
			{
				inflateEnd(&strm);
				return 0;
			}
			if (got == 0)
				eof = 1;
			strm.next_in = in_buf;
			strm.avail_in = (uInt)got;
		}

		strm.next_out = out_buf;
		strm.avail_out = sizeof(out_buf);
		rc = inflate(&strm, eof ? Z_FINISH : Z_NO_FLUSH);

		{
			unsigned long produced = (unsigned long)(sizeof(out_buf) - strm.avail_out);

			if (produced > 0 && !write_cb(ctx, out_buf, produced))
			{
				inflateEnd(&strm);
				return 0;
			}
		}

		if (rc == Z_STREAM_END)
		{
			inflateEnd(&strm);
			return 1;
		}
		if (rc != Z_OK && rc != Z_BUF_ERROR)
		{
			inflateEnd(&strm);
			return 0;
		}
		if (eof && strm.avail_in == 0 && rc == Z_BUF_ERROR)
		{
			inflateEnd(&strm);
			return 0;
		}
	}
}

int spv3_inflate_raw_cb(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	int (*write_cb)(void *ctx, const void *buf, unsigned long len),
	void *ctx)
{
	return spv3_inflate_stream_with_window(read_cb, write_cb, ctx, -MAX_WBITS);
}

struct spv3_inflate_reader
{
	z_stream strm;
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read);
	void *ctx;
	unsigned char in_buf[65536];
	int eof;
	int stream_end;
};

struct spv3_inflate_reader *spv3_inflate_reader_open(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	void *ctx)
{
	struct spv3_inflate_reader *r;

	if (!read_cb)
		return NULL;
	r = (struct spv3_inflate_reader *)calloc(1, sizeof(*r));
	if (!r)
		return NULL;
	r->read_cb = read_cb;
	r->ctx = ctx;
	if (inflateInit2(&r->strm, -MAX_WBITS) != Z_OK)
	{
		free(r);
		return NULL;
	}
	return r;
}

int spv3_inflate_reader_read(
	struct spv3_inflate_reader *r,
	void *out_buf,
	unsigned long cap,
	unsigned long *out_got)
{
	if (out_got)
		*out_got = 0;
	if (!r || !out_buf || !out_got)
		return 0;
	if (cap == 0 || r->stream_end)
		return 1;

	r->strm.next_out = (Bytef *)out_buf;
	r->strm.avail_out = (uInt)cap;

	while (r->strm.avail_out > 0 && !r->stream_end)
	{
		int rc;

		if (r->strm.avail_in == 0 && !r->eof)
		{
			unsigned long got = 0;

			if (!r->read_cb(r->ctx, r->in_buf, sizeof(r->in_buf), &got))
				return 0;
			if (got == 0)
				r->eof = 1;
			r->strm.next_in = r->in_buf;
			r->strm.avail_in = (uInt)got;
		}

		rc = inflate(&r->strm, r->eof ? Z_FINISH : Z_NO_FLUSH);
		if (rc == Z_STREAM_END)
		{
			r->stream_end = 1;
			break;
		}
		if (rc != Z_OK && rc != Z_BUF_ERROR)
			return 0;
		if (r->eof && r->strm.avail_in == 0 && rc == Z_BUF_ERROR)
		{
			if (r->strm.avail_out > 0)
				return 0;
			break;
		}
	}

	*out_got = (unsigned long)(cap - r->strm.avail_out);
	return 1;
}

void spv3_inflate_reader_close(struct spv3_inflate_reader *r)
{
	if (!r)
		return;
	inflateEnd(&r->strm);
	free(r);
}

unsigned long spv3_crc32_update(unsigned long crc, const void *buf, unsigned long len)
{
	return (unsigned long)crc32((uLong)crc, (const Bytef *)buf, (uInt)len);
}
