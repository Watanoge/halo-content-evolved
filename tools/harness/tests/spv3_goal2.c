#include "harness.h"
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
	SPV3_VM_XML_MAX_BYTES = 262144
};

static boolean test_spv3_theme = FALSE;
static boolean test_opensauce_map = FALSE;
static boolean test_main_menu = FALSE;
static unsigned long test_config_rev = 1;
static int test_cfg_doom = 0;
static int test_cfg_photo = 0;
static int test_cfg_bars = 1;

static unsigned char const *test_inflate_payload = NULL;
static size_t test_inflate_len = 0;
static int test_inflate_should_fail = 0;

static boolean launchpad_is_spv3_theme_active(void) { return test_spv3_theme; }
static boolean opensauce_map_active(void) { return test_opensauce_map; }
static boolean main_menu_is_active(void) { return test_main_menu; }
static unsigned long config_changes(void) { return test_config_rev; }

static int config_boolean(char const *name)
{
	if (strcmp(name, "spv3.doom_mode") == 0)
		return test_cfg_doom;
	if (strcmp(name, "spv3.photo_mode") == 0)
		return test_cfg_photo;
	if (strcmp(name, "spv3.cinematic_bars") == 0)
		return test_cfg_bars;
	return 0;
}

static int spv3_inflate_raw_cb(
	int (*read_cb)(void *ctx, void *buf, unsigned long cap, unsigned long *out_read),
	int (*write_cb)(void *ctx, const void *buf, unsigned long len),
	void *ctx)
{
	unsigned char scratch[64];
	unsigned long got = 0;

	if (test_inflate_should_fail || !read_cb || !write_cb)
		return 0;
	if (!read_cb(ctx, scratch, sizeof(scratch), &got))
		return 0;
	if (test_inflate_payload && test_inflate_len > 0)
		return write_cb(ctx, test_inflate_payload, (unsigned long)test_inflate_len);
	return 0;
}

static struct
{
	short value;
} video_choices[80];

#include "under_test.inc"

static void append_utf16le_with_bom(unsigned char *out, size_t *out_len, char const *ascii)
{
	size_t n = 0;
	size_t i;

	out[n++] = 0xFF;
	out[n++] = 0xFE;
	for (i = 0; ascii[i]; i++)
	{
		out[n++] = (unsigned char)ascii[i];
		out[n++] = 0x00;
	}
	*out_len = n;
}

int main(int argc, char **argv)
{
	char const *case_name = argc > 1 ? argv[1] : "";
	CHECK(argc == 2, "case required");

	CASE("viewmodel-xml-parse-and-lookup")
	{
		static char const sample_xml[] =
			"<?xml version=\"1.0\" encoding=\"utf-16\"?>\n"
			"<ArrayOfWeapon>\n"
			"  <Weapon>\n"
			"    <Name>Picked up an M6D&amp;Test &lt;1&gt;</Name>\n"
			"    <I>-0.032</I>\n"
			"    <J>-0.06</J>\n"
			"    <K>-0.015</K>\n"
			"  </Weapon>\n"
			"  <Weapon>\n"
			"    <Name />\n"
			"    <I>-0.1</I>\n"
			"    <J>-0.2</J>\n"
			"    <K>-0.3</K>\n"
			"  </Weapon>\n"
			"  <Weapon>\n"
			"    <Name>Picked up NaN Weapon</Name>\n"
			"    <I>NaN</I>\n"
			"    <J>0</J>\n"
			"    <K>0</K>\n"
			"  </Weapon>\n"
			"  <Weapon>\n"
			"    <Name>Picked up Extreme Weapon</Name>\n"
			"    <I>150.0</I>\n"
			"    <J>0</J>\n"
			"    <K>0</K>\n"
			"  </Weapon>\n"
			"  <Weapon>\n"
			"    <Name>Picked up an Assault Rifle</Name>\n"
			"    <I>-0.055</I>\n"
			"    <J>-0.06</J>\n"
			"    <K>0.01</K>\n"
			"  </Weapon>\n"
			"</ArrayOfWeapon>\n";
		struct spv3_viewmodel_table tbl;
		real vi = 0.0f, vj = 0.0f, vk = 0.0f;

		CHECK(spv3_viewmodels_parse_xml(sample_xml, strlen(sample_xml), &tbl), "valid xml parses");
		CHECK(tbl.count == 2, "invalid/empty/NaN/out-of-range weapons skipped");
		CHECK(spv3_viewmodels_lookup(&tbl, "picked up an m6d&test <1>", &vi, &vj, &vk),
			"case-insensitive lookup + XML entity decode");
		CHECK(fabsf(vi - (-0.032f)) < 1e-5f && fabsf(vj - (-0.06f)) < 1e-5f && fabsf(vk - (-0.015f)) < 1e-5f,
			"parsed coordinates match");
		CHECK(spv3_viewmodels_lookup(&tbl, "Picked up an Assault Rifle", &vi, &vj, &vk),
			"second weapon lookup");
		CHECK(fabsf(vi - (-0.055f)) < 1e-5f && fabsf(vk - 0.01f) < 1e-5f, "second weapon values");
		CHECK(!spv3_viewmodels_lookup(&tbl, "Picked up NaN Weapon", &vi, &vj, &vk), "NaN weapon rejected");
		CHECK(!spv3_viewmodels_lookup(&tbl, "Picked up Extreme Weapon", &vi, &vj, &vk), "out-of-range rejected");
		return 0;
	}

	CASE("viewmodel-utf16-and-inflate-errors")
	{
		static char const utf16_src[] =
			"<ArrayOfWeapon><Weapon><Name>Picked up a BR</Name><I>-0.02</I><J>-0.04</J><K>-0.01</K></Weapon></ArrayOfWeapon>";
		unsigned char u16buf[512];
		size_t u16len = 0;
		unsigned char fake_in[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
		struct spv3_viewmodel_table tbl;
		real vi = 0.0f, vj = 0.0f, vk = 0.0f;

		append_utf16le_with_bom(u16buf, &u16len, utf16_src);
		test_inflate_should_fail = 0;
		test_inflate_payload = u16buf;
		test_inflate_len = u16len;
		CHECK(spv3_viewmodels_parse_compressed(fake_in, sizeof(fake_in), &tbl), "UTF-16LE BOM payload parses");
		CHECK(tbl.count == 1 && spv3_viewmodels_lookup(&tbl, "Picked up a BR", &vi, &vj, &vk),
			"UTF-16LE weapon found");

		/* Un-BOM'd UTF-16LE starting with '<' 0x00 */
		test_inflate_payload = u16buf + 2;
		test_inflate_len = u16len - 2;
		CHECK(spv3_viewmodels_parse_compressed(fake_in, sizeof(fake_in), &tbl), "un-BOM UTF-16LE parses");
		CHECK(tbl.count == 1, "un-BOM UTF-16LE count 1");

		/* Inflate error rejected cleanly */
		test_inflate_should_fail = 1;
		CHECK(!spv3_viewmodels_parse_compressed(fake_in, sizeof(fake_in), &tbl), "inflate error returns FALSE");
		CHECK(!spv3_viewmodels_parse_compressed(NULL, 0, &tbl), "NULL input returns FALSE");
		return 0;
	}

	CASE("spv3-mode-isolation-and-precedence")
	{
		/* Non-SPV3 context: everything stays disabled regardless of config */
		test_spv3_theme = FALSE;
		test_opensauce_map = FALSE;
		test_main_menu = FALSE;
		test_cfg_doom = 1;
		test_cfg_photo = 1;
		test_cfg_bars = 0;
		test_config_rev++;
		CHECK(!spv3_doom_mode_active(), "DOOM inactive outside SPV3");
		CHECK(!spv3_photo_mode_active(), "Photo inactive outside SPV3");
		CHECK(!spv3_cinematic_bars_hidden(), "Cinematic bars untouched outside SPV3");

		/* SPV3 context in main menu: DOOM & Photo inactive so menu camera/HUD remain normal */
		test_spv3_theme = TRUE;
		test_main_menu = TRUE;
		test_config_rev++;
		CHECK(!spv3_doom_mode_active(), "DOOM inactive in main menu");
		CHECK(!spv3_photo_mode_active(), "Photo inactive in main menu");
		CHECK(spv3_cinematic_bars_hidden(), "cinematic bars setting active in SPV3 context");

		/* In-game SPV3 with Photo Mode ON + DOOM Mode ON: Photo hides viewmodel (takes precedence) */
		test_main_menu = FALSE;
		test_cfg_doom = 1;
		test_cfg_photo = 1;
		test_config_rev++;
		CHECK(spv3_photo_mode_active(), "Photo active in-game SPV3");
		CHECK(!spv3_doom_mode_active(), "DOOM suppressed when Photo active");

		/* Photo OFF, DOOM ON, bars ON: DOOM active, bars not hidden */
		test_cfg_photo = 0;
		test_cfg_bars = 1;
		test_config_rev++;
		CHECK(!spv3_photo_mode_active(), "Photo off");
		CHECK(spv3_doom_mode_active(), "DOOM active when Photo off");
		CHECK(!spv3_cinematic_bars_hidden(), "bars shown when spv3.cinematic_bars=1");
		return 0;
	}

	CASE("spv3-quality-presets")
	{
		memset(video_choices, 0, sizeof(video_choices));
		video_choices[V_SPV3_GAMMA].value = 4;
		video_choices[V_SPV3_DOOM_MODE].value = 1;

		/* Preset 1 = VERY LOW (Game.cs): Post/Adaptive HDR ON, GBuffer/DOF/MXAO/Vol/SSR/Grain OFF */
		spv3_preset_apply_choices(1);
		CHECK(video_choices[V_SPV3_POST].value == 1, "very_low post on");
		CHECK(video_choices[V_SPV3_ADAPTIVE_HDR].value == 1, "very_low adaptive_hdr on");
		CHECK(video_choices[V_SPV3_BLOOM].value == 0, "very_low bloom off");
		CHECK(video_choices[V_SPV3_GBUFFER].value == 0, "very_low gbuffer off");
		CHECK(video_choices[V_SPV3_VISOR].value == 0, "very_low visor off");
		CHECK(video_choices[V_SPV3_VOLUMETRIC].value == 0, "very_low volumetric off");
		CHECK(video_choices[V_SPV3_SSR].value == 0, "very_low ssr off");
		CHECK(video_choices[V_SPV3_GAMMA].value == 4, "preset preserves user gamma");
		CHECK(video_choices[V_SPV3_DOOM_MODE].value == 1, "preset preserves user DOOM mode");

		/* Preset 4 = HIGH (Game.cs): Volumetric ON, MXAO/DoF/Motion Blur Low (2), Film Grain ON, SSR OFF */
		spv3_preset_apply_choices(4);
		CHECK(video_choices[V_SPV3_POST].value == 1, "high post on");
		CHECK(video_choices[V_SPV3_MXAO].value == 1 && video_choices[V_SPV3_DOF].value == 1, "high mxao/dof low");
		CHECK(video_choices[V_SPV3_MBLUR].value == 2, "high mblur low");
		CHECK(video_choices[V_SPV3_GRAIN].value == 1, "high grain on");
		CHECK(video_choices[V_SPV3_VOLUMETRIC].value == 1, "high volumetric on");
		CHECK(video_choices[V_SPV3_SSR].value == 0, "high ssr off");
		CHECK(video_choices[V_SPV3_ADAPTIVE_HDR].value == 1 && video_choices[V_SPV3_DEBAND].value == 1,
			"high HDR + deband on");

		/* Preset 6 = ULTRA: SSR, Volumetrics, MXAO High, DoF High, MBlur High, Grain ON */
		spv3_preset_apply_choices(6);
		CHECK(video_choices[V_SPV3_MXAO].value == 2 && video_choices[V_SPV3_DOF].value == 2, "ultra mxao/dof high");
		CHECK(video_choices[V_SPV3_MBLUR].value == 3, "ultra mblur high");
		CHECK(video_choices[V_SPV3_VOLUMETRIC].value == 1 && video_choices[V_SPV3_SSR].value == 1,
			"ultra volumetric + SSR on");
		CHECK(video_choices[V_SPV3_GRAIN].value == 1, "ultra grain on");

		/* Preset 0 = CUSTOM is a no-op */
		video_choices[V_SPV3_BLOOM].value = 0;
		spv3_preset_apply_choices(0);
		CHECK(video_choices[V_SPV3_BLOOM].value == 0, "custom preset leaves choices intact");

		/* Quality classifier includes SSR/Volumetrics/HDR/Deband but excludes gameplay toggles */
		CHECK(video_spv3_is_quality_choice(V_SPV3_VOLUMETRIC), "volumetric is quality choice");
		CHECK(video_spv3_is_quality_choice(V_SPV3_SSR), "ssr is quality choice");
		CHECK(video_spv3_is_quality_choice(V_SPV3_ADAPTIVE_HDR), "adaptive_hdr is quality choice");
		CHECK(!video_spv3_is_quality_choice(V_SPV3_DOOM_MODE), "doom_mode is not quality tier");
		CHECK(!video_spv3_is_quality_choice(V_SPV3_PHOTO_MODE), "photo_mode is not quality tier");
		return 0;
	}

	CHECK(0, "unknown case");
}
