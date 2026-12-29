@ r3dx_wz_arm.S (EXP-0118): the general stepping walker for the Z-buffered polygons that r3df_small_lines_arm and the flat
@ textured walker (r3df_w2_lines_arm) do not take: perspective, Gouraud, X-major sides. It is the W-buffered one's source
@ assembled a second time (W3Z: r3dx_w3_set_arm.S, r3df_w3_arm.S), in .palextz behind all other code.
@
@ int r3df_w3z_poly_arm(const r3df_poly *P, int la, int lb, uint32_t d3, r3df_kspan *k): a polygon's lines la .. lb - 1 of a
@ band; bit 31 of d3: it proves groups of pixels opaque (R3DF_SOLID, r3df_poly_nearer). C reference: r3df_w3_band and the band walker.
#define W3Z 1
#include "r3dx_w3_set_arm.S"
#undef W3_LINES
#include "r3df_w3_arm.S"
