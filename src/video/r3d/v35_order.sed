# The larger opt-in frame shifts the W walker into other cache sets.
# Exchange four warm helpers, leaving the hot stretch alone. The TNS
# frame is a little shorter, so pad to the same offset on both links.
s/\.text\.r3df_pal_blend)/.text.r3df_p1_z_eqw_arm)/
s/\.text\.r3df_p1_z_arm)/.text.r3df_palette_slow)/
/\.text\.r3df_w3_lines_arm)/i\
    . = MAX(., ALIGN(0x1000) - (0x1000 - 0x6c0));
/\.text\.r3df_pal_uniform_arm)/i\
    *(.text.r3df_pal_blend)\
    *(.text.r3df_p1_z_arm)
