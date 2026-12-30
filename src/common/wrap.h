/* Two's complement where the DS's own arithmetic wraps around: a shift of a negative number, a sum or a product that
 * leaves 32 (or 64) bits. In plain C and C++11 those are undefined, and the sanitizers stop at them (issue #101); written
 * so they are defined and give the same machine code. Macros, not functions, and used within a line: a profiled module
 * (pgo/, mk/pgo.mk) keeps its counters only while its functions keep their line numbers and their branches. */
#ifndef WRAP_H
#define WRAP_H
#include <stdint.h>
#define WRAP_SHL(v, n)   ((int32_t) ((uint32_t) (v) << (n)))
#define WRAP_NEG(v)      ((int32_t) (0u - (uint32_t) (v)))
#define WRAP_ADD(a, b)   ((int32_t) ((uint32_t) (a) + (uint32_t) (b)))
#define WRAP_SUB(a, b)   ((int32_t) ((uint32_t) (a) - (uint32_t) (b)))
#define WRAP_MUL(a, b)   ((int32_t) ((uint32_t) (a) * (uint32_t) (b)))
#define WRAP_MLA(a, b, c) ((int32_t) ((uint32_t) (a) + (uint32_t) (b) * (uint32_t) (c)))   /* a + b * c */
#define WRAP_PROD(a, b)  ((uint64_t) ((int64_t) (a) * (b)))       /* a 64-bit product, to be summed */
#define WRAP_Q12(sum)    ((int32_t) ((int64_t) (sum) >> 12))      /* that sum in 20.12 */
#endif
