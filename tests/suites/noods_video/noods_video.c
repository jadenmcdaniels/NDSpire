/* noods_video: hidden-screen skip and frameskip on the 8 homebrew ROMs (see video_skip.h for the checks).
 * Each ROM from boot, frames 0-329 with A and START pressed now and then, then 60 frames drawn in full. */
#include "video_skip.h"

#define TR NDSPIRE_TESTROMS_DIR
#define KEYS "keys=60-330:a@45/3,100-330:start@97/3,150-330:right@80/20"
static const vs_scene_t scenes[] = {
    { "rockwrestler", TR "rockwrestler.nds", KEYS, 0, 330 },
    { "jamclown", TR "jamclown.nds", KEYS, 0, 330 },
    { "delve", TR "delve.nds", KEYS, 0, 330 },
    { "spirits_ds", TR "spirits_ds.nds", KEYS, 0, 330 },
    { "speedtrap", TR "speedtrap.nds", KEYS, 0, 330 },
    { "nmap", TR "nmap.nds", KEYS, 0, 330 },
    { "minecraftds", TR "minecraftds.nds", KEYS, 0, 330 },
    { "traffic_escape", TR "traffic_escape.nds", KEYS, 0, 330 },
};

/* the 3D ROMs again with the fast 3D rasteriser (r3d=fast, src/video/r3d/r3df.h): its frames follow the same rule */
extern int nds_r3d_mode;
static const vs_scene_t fast_scenes[] = {
    { "jamclown_fast", TR "jamclown.nds", KEYS, 0, 330 },
    { "delve_fast", TR "delve.nds", KEYS, 0, 330 },
    { "nmap_fast", TR "nmap.nds", KEYS, 0, 330 },
    { "minecraftds_fast", TR "minecraftds.nds", KEYS, 0, 330 },
    { "traffic_escape_fast", TR "traffic_escape.nds", KEYS, 0, 330 },
};

void suite_run(void)
{
    for (unsigned i = 0; i < sizeof scenes / sizeof *scenes; i++) vs_scene(&scenes[i]);
    nds_r3d_mode = 1;
    vs_geom_too = 1; /* geom2: the 3D ROMs with the fast rasteriser also with the geometry skip */
    for (unsigned i = 0; i < sizeof fast_scenes / sizeof *fast_scenes; i++) vs_scene(&fast_scenes[i]);
    vs_geom_too = 0;
    nds_r3d_mode = 0;
    fprintf(stderr, "noods_video: geometry skip: %u swaps skipped, %u replays\n", (unsigned) vs_geom_skipped,
            (unsigned) vs_geom_replays);
    CHECK(vs_geom_skipped > 100);
    CHECK(vs_geom_replays > 10);
}
