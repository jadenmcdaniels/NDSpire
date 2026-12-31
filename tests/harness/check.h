/* Unit-test harness. A suite is a C file that defines `void suite_run(void)` and calls CHECK*.
 * tests/harness/main.c supplies main(): it runs suite_run, prints "<suite> N checks, F failed"
 * and exits 1 if anything failed. See TESTING.md section 2. */
#ifndef NDS4_CHECK_H
#define NDS4_CHECK_H
#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t checks, failed; } check_counts_t;

void check_report(int ok, const char *expr, const char *file, int line);
void check_report_u32(uint32_t a, uint32_t b, const char *ea, const char *eb, const char *file, int line);
void check_report_mem(const void *a, const void *b, size_t n, const char *ea, const char *eb,
                      const char *file, int line);

check_counts_t check_counts(void);
/* Silent nested scope for testing the harness itself: failures inside are counted apart,
 * not printed, and do not count against the suite. check_pop returns the scope's counts. */
void check_push(void);
check_counts_t check_pop(void);
/* Prints the summary line and returns the process exit status (0 pass, 1 fail). */
int check_finish(void);

extern int check_argc;
extern char **check_argv;

/* Provided by the suite. */
void suite_run(void);
/* Optional (weak default returns -1): called first when there are command-line arguments.
 * Return -1 to run suite_run normally, or an exit status to exit with. */
int suite_probe(int argc, char **argv);

#ifndef NDSPIRE_BUILD_DIR
#define NDSPIRE_BUILD_DIR "build"
#endif

#define CHECK(cond)            check_report(!!(cond), #cond, __FILE__, __LINE__)
#define CHECK_EQ_U32(a, b)     check_report_u32((uint32_t) (a), (uint32_t) (b), #a, #b, __FILE__, __LINE__)
#define CHECK_MEM(a, b, n)     check_report_mem((a), (b), (n), #a, #b, __FILE__, __LINE__)
#endif
