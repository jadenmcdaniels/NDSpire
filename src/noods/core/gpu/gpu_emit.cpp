// W1.3 (EXP-0113, src/video/r3d/r3df_lcd.h): where the 3D raster may write the next frame's picture. A file of its own:
// gpu.cpp is compiled with a trained profile that an added line or branch would void.
#include "../core.h"

R3DF_LCD_FN void Gpu::emit3D() {
    // Before each frame is run (noods_core.cpp push_video, line 192). The raster draws its 3D at line 215, long before
    // the 2D batch knows what covers it, so this is a guess: engine A's screen will be shown, and at least half the
    // lines of its last drawn picture were the 3D lines themselves. A wrong one costs the writes only: the 2D batch
    // draws every strip that is not pure 3D or that goes to another target. turnLatch (line 0) ends the offer, so
    // that no 3D drawn late or again writes over lines the 2D has drawn
    r3df_lcd.at = r3df_lcd.sent = nullptr;
    r3df_lcd.lutless = 0;
    if (vCount > 0 && vCount < 192) return; // mid-frame state load: line 0 will not run to disarm the offer
    int s = (powCnt1 & BIT(15)) ? 0 : 1;
    if (!nds_r3d_emit || !wantRender || !out565 || stripFn || !(wantShown & BIT(s))) return;
    const GpuTurn &t = core->gpuTurn;
    int lines = 0;
    for (int i = 0; i < 6; i++) lines += __builtin_popcount(t.d3Lines[0][i]);
    if (lines < 96 && nds_r3d_emit != 2) return; // (2: always, to test wrong guesses)
    r3df_lcd.screen = s;
    if (wantShown == BIT(s) && t.want[s]) {
        r3df_lcd.at = t.want[s];
        r3df_lcd.dx = (int)t.pitch[s];
        r3df_lcd.dy = -1;
    }
    else { // no turn target: the RGB565 picture (turnLatch: what it held is gone when the raster wrote to it)
        r3df_lcd.at = (uint16_t *)frameBuf[s];
        r3df_lcd.dx = 1;
        r3df_lcd.dy = 256;
    }
}
