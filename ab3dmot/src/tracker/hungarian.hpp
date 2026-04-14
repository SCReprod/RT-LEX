#pragma once
// ---------------------------------------------------------------------------
// Hungarian — Munkres / Kuhn-Munkres O(n^3) assignment algorithm.
// Given an N×M cost matrix, returns optimal assignment.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace ab3dmot_bench {

struct HungarianResult {
    std::vector<std::pair<int, int>> matches;         // (row, col)
    std::vector<int> unmatched_rows;
    std::vector<int> unmatched_cols;
};

/// Solve the assignment problem with cost_matrix[i][j].
/// Pairs with cost > threshold are rejected.
/// num_cols must be provided when cost_matrix may have 0 rows.
inline HungarianResult hungarian_match(
    const std::vector<std::vector<float>>& cost_matrix,
    float threshold,
    int num_cols = -1)
{
    HungarianResult result;
    int N = static_cast<int>(cost_matrix.size());
    int M = (N > 0) ? static_cast<int>(cost_matrix[0].size())
                     : (num_cols >= 0 ? num_cols : 0);
    if (N == 0) {
        for (int j = 0; j < M; ++j) result.unmatched_cols.push_back(j);
        return result;
    }
    if (M == 0) {
        for (int i = 0; i < N; ++i) result.unmatched_rows.push_back(i);
        return result;
    }

    int dim = std::max(N, M);
    const float INF = 1e9f;

    // Pad cost matrix to square
    std::vector<std::vector<float>> C(dim, std::vector<float>(dim, 0.0f));
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < M; ++j)
            C[i][j] = cost_matrix[i][j];

    // u[i], v[j] — potentials
    std::vector<float> u(dim + 1, 0.0f), v(dim + 1, 0.0f);
    std::vector<int> p(dim + 1, 0), way(dim + 1, 0);

    for (int i = 1; i <= dim; ++i) {
        p[0] = i;
        int j0 = 0;
        std::vector<float> minv(dim + 1, INF);
        std::vector<bool>  used(dim + 1, false);

        do {
            used[j0] = true;
            int i0 = p[j0];
            float delta = INF;
            int j1 = -1;
            for (int j = 1; j <= dim; ++j) {
                if (used[j]) continue;
                float cur = C[i0 - 1][j - 1] - u[i0] - v[j];
                if (cur < minv[j]) {
                    minv[j] = cur;
                    way[j] = j0;
                }
                if (minv[j] < delta) {
                    delta = minv[j];
                    j1 = j;
                }
            }
            for (int j = 0; j <= dim; ++j) {
                if (used[j]) {
                    u[p[j]] += delta;
                    v[j] -= delta;
                } else {
                    minv[j] -= delta;
                }
            }
            j0 = j1;
        } while (p[j0] != 0);

        do {
            int j1 = way[j0];
            p[j0] = p[j1];
            j0 = j1;
        } while (j0 != 0);
    }

    // Extract assignment
    std::vector<int> row_assignment(N, -1);
    std::vector<int> col_assignment(M, -1);
    for (int j = 1; j <= dim; ++j) {
        if (p[j] != 0 && p[j] - 1 < N && j - 1 < M) {
            int r = p[j] - 1;
            int c = j - 1;
            if (cost_matrix[r][c] <= threshold) {
                row_assignment[r] = c;
                col_assignment[c] = r;
            }
        }
    }

    // Classify
    for (int i = 0; i < N; ++i) {
        if (row_assignment[i] >= 0)
            result.matches.push_back({i, row_assignment[i]});
        else
            result.unmatched_rows.push_back(i);
    }
    for (int j = 0; j < M; ++j) {
        if (col_assignment[j] < 0)
            result.unmatched_cols.push_back(j);
    }
    return result;
}

}  // namespace ab3dmot_bench
