#include <stdio.h>
#include <string.h>
#include "harness.h"

#define VIDEO_CHOICES 96

static struct
{
	short value;
} video_choices[VIDEO_CHOICES];

#include "under_test.inc"

int main(int argc, char **argv)
{
	const char *which = argc > 1 ? argv[1] : "";

	if (strcmp(which, "all-six-game-cs-presets") == 0)
	{
		memset(video_choices, 0, sizeof(video_choices));

		/* 1 = Very Low: adaptive_hdr=1, post=1, everything else off */
		spv3_preset_apply_choices(1);
		CHECK(spv3_preset_tiers[0].anisotropic == 0, "very_low anisotropic off");
		CHECK(video_choices[V_SPV3_POST].value == 1, "very_low post on");
		CHECK(video_choices[V_SPV3_ADAPTIVE_HDR].value == 1, "very_low adaptive_hdr on");
		CHECK(video_choices[V_SPV3_BLOOM].value == 0 && video_choices[V_SPV3_MXAO].value == 0, "very_low bloom/mxao off");
		CHECK(video_choices[V_SPV3_DOF].value == 0 && video_choices[V_SPV3_MBLUR].value == 0, "very_low dof/mblur off");
		CHECK(video_choices[V_SPV3_VOLUMETRIC].value == 0 && video_choices[V_SPV3_SSR].value == 0, "very_low vol/ssr off");
		CHECK(video_choices[V_SPV3_GRAIN].value == 0 && video_choices[V_SPV3_GBUFFER].value == 0, "very_low grain/gbuffer off");

		/* 2 = Low: + volumetric, lens_dirt, gbuffer, depth_fade */
		spv3_preset_apply_choices(2);
		CHECK(spv3_preset_tiers[1].anisotropic == 0, "low anisotropic off");
		CHECK(video_choices[V_SPV3_VOLUMETRIC].value == 1 && video_choices[V_SPV3_DIRT].value == 1, "low vol/dirt on");
		CHECK(video_choices[V_SPV3_GBUFFER].value == 1 && video_choices[V_SPV3_DEPTH_FADE].value == 1, "low gbuffer/dfade on");
		CHECK(video_choices[V_SPV3_BLOOM].value == 0 && video_choices[V_SPV3_DOF].value == 0, "low bloom/dof off");

		/* 3 = Medium: + bloom, dof=1(low), mblur=1(built-in), flare, visor, deband, sharpen, anisotropic=1 */
		spv3_preset_apply_choices(3);
		CHECK(spv3_preset_tiers[2].anisotropic == 1, "medium anisotropic on");
		CHECK(video_choices[V_SPV3_BLOOM].value == 1 && video_choices[V_SPV3_DOF].value == 1, "medium bloom/dof on");
		CHECK(video_choices[V_SPV3_MBLUR].value == 1, "medium mblur built-in");
		CHECK(video_choices[V_SPV3_FLARE].value == 1 && video_choices[V_SPV3_VISOR].value == 1, "medium flare/visor on");
		CHECK(video_choices[V_SPV3_DEBAND].value == 1 && video_choices[V_SPV3_SHARPEN].value == 1, "medium deband/sharpen on");
		CHECK(video_choices[V_SPV3_MXAO].value == 0 && video_choices[V_SPV3_GRAIN].value == 0, "medium mxao/grain off");

		/* 4 = High: + mxao=1(low), mblur=2(low), grain=1, ssr=0 */
		spv3_preset_apply_choices(4);
		CHECK(spv3_preset_tiers[3].anisotropic == 1, "high anisotropic on");
		CHECK(video_choices[V_SPV3_MXAO].value == 1 && video_choices[V_SPV3_DOF].value == 1, "high mxao/dof low");
		CHECK(video_choices[V_SPV3_MBLUR].value == 2 && video_choices[V_SPV3_GRAIN].value == 1, "high mblur low + grain");
		CHECK(video_choices[V_SPV3_SSR].value == 0, "high ssr off");

		/* 5 = Very High: mxao=2(high), dof=2(high), mblur=3(high), ssr=0 */
		spv3_preset_apply_choices(5);
		CHECK(spv3_preset_tiers[4].anisotropic == 1, "very_high anisotropic on");
		CHECK(video_choices[V_SPV3_MXAO].value == 2 && video_choices[V_SPV3_DOF].value == 2, "very_high mxao/dof high");
		CHECK(video_choices[V_SPV3_MBLUR].value == 3 && video_choices[V_SPV3_SSR].value == 0, "very_high mblur high + ssr off");

		/* 6 = Ultra: all on including ssr=1 */
		spv3_preset_apply_choices(6);
		CHECK(spv3_preset_tiers[5].anisotropic == 1, "ultra anisotropic on");
		CHECK(video_choices[V_SPV3_SSR].value == 1 && video_choices[V_SPV3_GRAIN].value == 1, "ultra ssr + grain on");
		CHECK(video_choices[V_SPV3_MXAO].value == 2 && video_choices[V_SPV3_MBLUR].value == 3, "ultra mxao/mblur high");

		return 0;
	}

	fprintf(stderr, "unknown test case: %s\n", which);
	return 1;
}
