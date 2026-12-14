/* noods_video_games (make test-games): hidden-screen skip and frameskip on the three bench games (your own dumps), with the
 * noods_games key scripts, over windows with scene changes (see video_skip.h for the checks):
 *   mkds 1700-2199: black loading screen, the course intro, the countdown and the race start;
 *   nsmb 2600-3099: World 1 map, the "World 1-1" card, the level's fade-in and the first steps;
 *   platinum 18600-19099: inside the house, the walk out of the door (fade, map load), Twinleaf Town. */
#include "video_skip.h"

#define G NDSPIRE_GAMES_DIR
static const vs_scene_t scenes[] = {
    { "mkds", G "mkds.nds", "@tests/suites/noods_games/mkds.keys", 1700, 500 },
    { "nsmb", G "nsmb.nds", "@tests/suites/noods_games/nsmb.keys", 2600, 500 },
    { "platinum", G "platinum.nds", "@tests/suites/noods_games/platinum.keys", 18600, 500 },
};

/* the same windows with the fast 3D rasteriser (r3d=fast, src/video/r3d/r3df.h) */
extern int nds_r3d_mode;
static const vs_scene_t fast_scenes[] = {
    { "mkds_fast", G "mkds.nds", "@tests/suites/noods_games/mkds.keys", 1700, 500 },
    { "nsmb_fast", G "nsmb.nds", "@tests/suites/noods_games/nsmb.keys", 2600, 500 },
    { "platinum_fast", G "platinum.nds", "@tests/suites/noods_games/platinum.keys", 18600, 500 },
};

void suite_run(void)
{
    for (unsigned i = 0; i < sizeof scenes / sizeof *scenes; i++) vs_scene(&scenes[i]);
    nds_r3d_mode = 1;
    vs_geom_too = 1; /* geom2: the fast rasteriser's windows also with the geometry skip */
    for (unsigned i = 0; i < sizeof fast_scenes / sizeof *fast_scenes; i++) vs_scene(&fast_scenes[i]);
    vs_geom_too = 0;
    fprintf(stderr, "noods_video_games: geometry skip: %u swaps skipped, %u replays\n", (unsigned) vs_geom_skipped,
            (unsigned) vs_geom_replays);
    CHECK(vs_geom_skipped > 500);
    CHECK(vs_geom_replays > 50);
    nds_r3d_mode = 0;
}
