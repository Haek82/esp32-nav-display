/* Internal: WMM2025 coefficient table (see wmm2025_cof.c). */
#pragma once
#define NM_WMM_NMAX  12
#define NM_WMM_NCOEF 90

typedef struct {
    unsigned char n, m;
    double g, h, gd, hd;
} nm_wmm_coef_t;

extern const double nm_wmm2025_epoch;
extern const nm_wmm_coef_t nm_wmm2025_cof[NM_WMM_NCOEF];
