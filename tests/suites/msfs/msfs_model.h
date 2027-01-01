/* Written from scratch for NDSpire: msfs_model.c, run by msfs_test.c's suite_run. */
#ifndef MSFS_MODEL_H
#define MSFS_MODEL_H
#include "msfs.h"
#include <stdint.h>
void model_run(void);
void model_check_upcase_table(const uint8_t *img);

/* What the writing flags under test change for the model (one place: wr_open and wr_close ask here). */
static inline unsigned model_extra_flags(uint32_t r) { (void)r; return 0u; }
static inline int model_open_refused(msfs_err_t rc) { (void)rc; return 0; }
static inline int model_starts_empty(unsigned flags) { return (flags & (MSFS_O_TRUNC | MSFS_O_DEFER_CREATE)) == (MSFS_O_TRUNC | MSFS_O_DEFER_CREATE); }
#endif
