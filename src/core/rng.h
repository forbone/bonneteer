/* rng.h - small deterministic PCG32 random number generator.
 *
 * Everything procedural (characters, and whatever a game generates) should take an
 * explicit Rng or seed so results are reproducible from a single number.
 */
#ifndef CORE_RNG_H
#define CORE_RNG_H

#include <stdbool.h>
#include <stdint.h>

typedef struct Rng {
    uint64_t state;
    uint64_t inc;
} Rng;

void     rng_seed(Rng *r, uint64_t seed);
uint32_t rng_next(Rng *r);
float    rng_float(Rng *r);                          /* [0, 1) */
float    rng_range(Rng *r, float lo, float hi);      /* [lo, hi) */
int      rng_int(Rng *r, int lo, int hi);            /* [lo, hi] inclusive */
bool     rng_chance(Rng *r, float p);
float    rng_gauss(Rng *r);                          /* approx. normal, mean 0, sd 1 */
int      rng_pick_weighted(Rng *r, const float *weights, int count);

#endif
