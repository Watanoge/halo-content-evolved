#include "harness.h"

typedef union rectangle2d {
	struct {
		short y0, x0, y1, x1;
	};
	short n[4];
} rectangle2d;

#define MIN(a, b) ((a) < (b) ? (a) : (b))

#include "under_test.inc"

static int nearf(real a, real b)
{
	real d = a - b;
	return d > -0.001f && d < 0.001f;
}

int main(void)
{
	real dx = 0.0f, dy = 0.0f;
	/* 16:9 single-player (480p coords: 7.5% CRT safe margin = x0=64, y0=36) */
	rectangle2d win_16_9 = { { 36, 64, 444, 789 } };
	rectangle2d vp_16_9 = { { 0, 0, 480, 853 } };
	/* 4:3 single-player */
	rectangle2d win_4_3 = { { 36, 48, 444, 592 } };
	rectangle2d vp_4_3 = { { 0, 0, 480, 640 } };
	/* Bottom split-screen viewport (top_gap == 4 -> no lift into top screen) */
	rectangle2d win_split = { { 244, 48, 444, 592 } };
	rectangle2d vp_split = { { 240, 0, 480, 640 } };
	/* Narrow viewport (side_gap == 6 -> clamped so never offscreen) */
	rectangle2d win_narrow = { { 36, 6, 444, 634 } };
	rectangle2d vp_narrow = { { 0, 0, 480, 640 } };

	/* 1. 16:9 symmetrical top-left / top-right */
	spv3_hud_top_corner_offset_compute(0, &win_16_9, &vp_16_9, 1.0f, &dx, &dy);
	CHECK(nearf(dx, -14.0f) && nearf(dy, -28.0f), "16:9 top-left expected (-14,-28), got (%g,%g)", dx, dy);
	spv3_hud_top_corner_offset_compute(1, &win_16_9, &vp_16_9, 1.0f, &dx, &dy);
	CHECK(nearf(dx, 14.0f) && nearf(dy, -28.0f), "16:9 top-right expected (+14,-28), got (%g,%g)", dx, dy);

	/* 2. Center, bottom-left, bottom-right stay untouched */
	spv3_hud_top_corner_offset_compute(4, &win_16_9, &vp_16_9, 1.0f, &dx, &dy);
	CHECK(nearf(dx, 0.0f) && nearf(dy, 0.0f), "center must remain (0,0)");
	spv3_hud_top_corner_offset_compute(2, &win_16_9, &vp_16_9, 1.0f, &dx, &dy);
	CHECK(nearf(dx, 0.0f) && nearf(dy, 0.0f), "bottom-left must remain (0,0)");
	spv3_hud_top_corner_offset_compute(3, &win_16_9, &vp_16_9, 1.0f, &dx, &dy);
	CHECK(nearf(dx, 0.0f) && nearf(dy, 0.0f), "bottom-right must remain (0,0)");

	/* 3. 4:3 symmetrical top-left / top-right with scale */
	spv3_hud_top_corner_offset_compute(0, &win_4_3, &vp_4_3, 2.0f, &dx, &dy);
	CHECK(nearf(dx, -28.0f) && nearf(dy, -56.0f), "4:3 scaled expected (-28,-56), got (%g,%g)", dx, dy);

	/* 4. Split-screen bottom viewport: top_gap=4 clamps lift to 0 */
	spv3_hud_top_corner_offset_compute(0, &win_split, &vp_split, 1.0f, &dx, &dy);
	CHECK(nearf(dy, 0.0f), "split-screen bottom dy must clamp to 0, got %g", dy);

	/* 5. Narrow side margin clamps outward x to 0 */
	spv3_hud_top_corner_offset_compute(0, &win_narrow, &vp_narrow, 1.0f, &dx, &dy);
	CHECK(nearf(dx, 0.0f) && nearf(dy, -28.0f), "narrow viewport dx must clamp to 0, got %g", dx);
	return 0;
}
