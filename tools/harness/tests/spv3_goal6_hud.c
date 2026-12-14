#include "harness.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static int test_spv3_theme = 0;
static int enabled = 1;

static int launchpad_is_spv3_theme_active(void)
{
	return test_spv3_theme;
}

int text_hires_enabled(void)
{
	return enabled;
}

#include "under_test.inc"

static int shb_header_valid(unsigned char const *hdr, unsigned long file_size,
	unsigned long *out_tw, unsigned long *out_th)
{
	unsigned long ow, oh, sc, tw, th, expected;

	if (!hdr || file_size <= 288UL)
		return 0;
	if (hdr[0] != 'S' || hdr[1] != 'H' || hdr[2] != 'B' || hdr[3] != '1')
		return 0;
	if (shb_read_u32(hdr + 4) != 1UL)
		return 0;
	ow = shb_read_u32(hdr + 268);
	oh = shb_read_u32(hdr + 272);
	sc = shb_read_u32(hdr + 276);
	if (ow == 0UL || oh == 0UL || sc == 0UL || sc > 16UL)
		return 0;
	tw = ow * sc;
	th = oh * sc;
	if (tw == 0UL || th == 0UL || tw > 4096UL || th > 4096UL)
		return 0;
	expected = 288UL + tw * th * 4UL;
	if (file_size != expected)
		return 0;
	if (out_tw) *out_tw = tw;
	if (out_th) *out_th = th;
	return 1;
}

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";
	CHECK(argc == 2, "case required");

	CASE("shb1-header-validation")
	{
		unsigned char hdr[288];
		unsigned long tw = 0, th = 0;

		memset(hdr, 0, sizeof(hdr));
		hdr[0] = 'S'; hdr[1] = 'H'; hdr[2] = 'B'; hdr[3] = '1';
		hdr[4] = 1; /* version = 1 */
		/* ow = 128 */
		hdr[268] = 128;
		/* oh = 128 */
		hdr[272] = 128;
		/* scale = 8 */
		hdr[276] = 8;

		CHECK(shb_read_u32(hdr + 4) == 1UL, "little-endian version decode");
		CHECK(shb_header_valid(hdr, 4194592UL, &tw, &th) == 1, "valid 1024x1024 SHB1");
		CHECK(tw == 1024UL && th == 1024UL, "scaled dimensions 1024x1024");
		CHECK(shb_header_valid(hdr, 4194591UL, NULL, NULL) == 0, "reject truncated file");

		hdr[3] = '2';
		CHECK(shb_header_valid(hdr, 4194592UL, NULL, NULL) == 0, "reject bad magic");
		hdr[3] = '1';
		hdr[4] = 2;
		CHECK(shb_header_valid(hdr, 4194592UL, NULL, NULL) == 0, "reject bad version");
	}

	CASE("spv3-sharp-text-tag-rules")
	{
		int fc = -1;
		float s;

		test_spv3_theme = 0;
		enabled = 1;
		s = text_hires_spv3_tag_scale("cmt\\ui\\hudv4.1\\text", 12.0f, &fc);
		CHECK(fabsf(s - 1.0f) < 1e-5f && fc == 0, "SPV3 inactive leaves scale 1.0");

		test_spv3_theme = 1;
		enabled = 0;
		s = text_hires_spv3_tag_scale("cmt\\ui\\hudv4.1\\text", 12.0f, &fc);
		CHECK(fabsf(s - 1.0f) < 1e-5f && fc == 0, "high_res_text off leaves scale 1.0");

		enabled = 1;
		s = text_hires_spv3_tag_scale("cmt\\ui\\hudv4.1\\text", 10.0f, &fc);
		CHECK(fabsf(s - 0.5f) < 1e-4f && fc == 1, "hudv4.1 targets 5px caps");

		s = text_hires_spv3_tag_scale("cmt\\ui\\shell\\terminal_ui", 12.0f, &fc);
		CHECK(fabsf(s - 0.5f) < 1e-4f && fc == 0, "terminal_ui targets 6px");

		s = text_hires_spv3_tag_scale("cmt\\ui\\shell\\solo_game\\pause_game\\hp", 12.0f, &fc);
		CHECK(fabsf(s - 0.5f) < 1e-4f && fc == 1, "pause_game\\hp targets 6px caps");

		s = text_hires_spv3_tag_scale("ui\\shell\\main_menu\\spv3_level_select\\tsce_splash_text", 15.0f, &fc);
		CHECK(fabsf(s - 0.5f) < 1e-4f && fc == 0, "tsce_splash_text targets 7.5px");

		s = text_hires_spv3_tag_scale("ui\\small_ui", 14.0f, &fc);
		CHECK(fabsf(s - 1.0f) < 1e-5f && fc == 0, "menu font keeps native scale & mixed case");

		s = text_hires_spv3_tag_scale("qtype2", 14.0f, &fc);
		CHECK(fabsf(s - 1.0f) < 1e-5f && fc == 0, "qtype2 keeps native scale & mixed case");
	}

	return 0;
}
