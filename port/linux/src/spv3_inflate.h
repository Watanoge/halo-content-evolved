#ifndef __SPV3_INFLATE_H
#define __SPV3_INFLATE_H

int spv3_inflate_raw_cb(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	int (*write_cb)(void *ctx, const void *buf, unsigned long len),
	void *ctx);

struct spv3_inflate_reader;

struct spv3_inflate_reader *spv3_inflate_reader_open(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	void *ctx);

int spv3_inflate_reader_read(
	struct spv3_inflate_reader *r,
	void *out_buf,
	unsigned long cap,
	unsigned long *out_got);

void spv3_inflate_reader_close(struct spv3_inflate_reader *r);

unsigned long spv3_crc32_update(unsigned long crc, const void *buf, unsigned long len);

#endif /* __SPV3_INFLATE_H */
