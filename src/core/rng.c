#include "core/rng.h"

void rng_seed(Rng *r, uint64_t seed)
{
    r->state = 0u;
    r->inc = (seed << 1u) | 1u;
    rng_next(r);
    r->state += seed ^ 0x853c49e6748fea9bULL;
    rng_next(r);
}

uint32_t rng_next(Rng *r)
{
    uint64_t old = r->state;
    r->state = old * 6364136223846793005ULL + r->inc;
    uint32_t xorshifted = (uint32_t)(((old >> 18u) ^ old) >> 27u);
    uint32_t rot = (uint32_t)(old >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
}

float rng_float(Rng *r)
{
    return (float)(rng_next(r) >> 8) * (1.0f / 16777216.0f);
}

float rng_range(Rng *r, float lo, float hi)
{
    return lo + (hi - lo) * rng_float(r);
}

int rng_int(Rng *r, int lo, int hi)
{
    if (hi <= lo) return lo;
    uint32_t span = (uint32_t)(hi - lo + 1);
    return lo + (int)(rng_next(r) % span);
}

bool rng_chance(Rng *r, float p)
{
    return rng_float(r) < p;
}

float rng_gauss(Rng *r)
{
    /* Irwin-Hall with 4 samples, rescaled to unit variance. Plenty for cosmetics. */
    float s = rng_float(r) + rng_float(r) + rng_float(r) + rng_float(r);
    return (s - 2.0f) * 1.7320508f;
}

int rng_pick_weighted(Rng *r, const float *w, int n)
{
    float total = 0.0f;
    int last = 0;
    for (int i = 0; i < n; i++) {
        if (w[i] > 0.0f) { total += w[i]; last = i; }
    }
    if (total <= 0.0f) return 0;
    float x = rng_float(r) * total;
    for (int i = 0; i < n; i++) {
        if (w[i] <= 0.0f) continue;
        if (x < w[i]) return i;
        x -= w[i];
    }
    return last;
}
