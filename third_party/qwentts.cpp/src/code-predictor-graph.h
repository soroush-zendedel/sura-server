#pragma once
// code-predictor-graph.h: one static predictor graph per flavor and
// batch width, built lazily, scheduler allocated for replay with an N
// code id upload per call. Positions, kv rows, and the causal mask
// bake in at build time because the frame cache layout repeats
// identically for every slot: the prefill always writes rows 0..1 and
// step g always appends at row g + 1. Baked input values are uploaded
// after the scheduler allocates their graph buffers.

#include "ggml.h"

#include <vector>

struct CodePredPassBake {
    struct ggml_tensor * pos;
    struct ggml_tensor * rows;
    struct ggml_tensor * mask;
    int                  T;
    int                  n_past;
};

struct CodePredGraph {
    struct ggml_context * ctx    = nullptr;
    struct ggml_cgraph *  gf     = nullptr;
    struct ggml_tensor *  logits = nullptr;  // [Vg, N] f32
    std::vector<CodePredPassBake> bake;
    int                   N      = 0;        // batch width this build covers
};

static void code_predictor_graph_free(CodePredGraph * cp) {
    if (cp->ctx) {
        ggml_free(cp->ctx);
        cp->ctx = nullptr;
    }
    cp->gf     = nullptr;
    cp->logits = nullptr;
    cp->bake.clear();
    cp->N      = 0;
}
