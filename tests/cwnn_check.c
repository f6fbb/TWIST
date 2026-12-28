/*
 * cwnn_check.c - the C network (core/cwnn.c) against ONNX Runtime
 *
 * The log-probabilities of DeepCW's narrow model for a fixed spectrogram,
 * as ONNX Runtime gives them (tests/cwnn_ref.h), must come out the same
 * here, to 1e-4 - on every compiler and platform the library is built on.
 *
 * This file is part of TWIST (GPL v3).
 */
#include <math.h>
#include <stdio.h>
#include "cwnn.h"
#include "cwnn_ref.h"

int main(void)
{
    static float lp[REF_TO * CWNN_CLASSES];
    int To = cwnn_run(ref_spec, REF_T, lp);
    if (To != REF_TO) { printf("FAIL frames %d, %d expected\n", To, REF_TO); return 1; }
    double worst = 0;
    int agree = 0;
    for (int t = 0; t < To; t++) {
        int a = 0, b = 0;
        for (int c = 0; c < CWNN_CLASSES; c++) {
            double d = fabs(lp[t * CWNN_CLASSES + c] - ref_logp[t * CWNN_CLASSES + c]);
            if (d > worst) worst = d;
            if (lp[t * CWNN_CLASSES + c] > lp[t * CWNN_CLASSES + a]) a = c;
            if (ref_logp[t * CWNN_CLASSES + c] > ref_logp[t * CWNN_CLASSES + b]) b = c;
        }
        agree += a == b;
    }
    printf("%s network: %d frames, largest difference %.2g, best class the same in %d/%d\n",
           worst < 1e-4 && agree == To ? "OK" : "FAIL", To, worst, agree, To);
    return !(worst < 1e-4 && agree == To);
}
