#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

enum class MatchKind { Unchanged, Forward, Unmatched };
struct ScrollMatch {
    MatchKind kind;
    int rows = 0;
};

namespace stitch {

struct Row {
    std::uint32_t hash = 0;
    int weight = 1;
};

inline std::vector<Row> Describe(const std::uint32_t* pixels, int width, int height) {
    std::vector<Row> rows(height);
    const int stride = std::max(1, width / 143);
    for (int y = 0; y < height; ++y) {
        const auto* line = pixels + std::size_t(y) * width;
        const auto color = line[width / 2] & 0x00ffffffu;
        std::uint32_t hash = 2166136261u;
        bool varied = false;
        for (int x = stride / 2; x < width; x += stride) {
            const auto value = line[x] & 0x00ffffffu;
            varied |= value != color;
            hash = (hash ^ value) * 16777619u;
        }
        rows[y] = {hash, varied ? 8 : 1};
    }
    for (int y = 1; y + 1 < height; ++y) {
        if (rows[y].weight == 1 && rows[y].hash != rows[y - 1].hash &&
            rows[y].hash != rows[y + 1].hash) rows[y].weight = 5;
    }
    return rows;
}

}  // namespace stitch

inline ScrollMatch MatchScroll(const std::uint32_t* previous, const std::uint32_t* current,
                               int width, int height) {
    if (width < 16 || height < 32) return {MatchKind::Unmatched};
    const auto before = stitch::Describe(previous, width, height);
    const auto after = stitch::Describe(current, width, height);
    int changed = 0;
    for (int y = 0; y < height; ++y) changed += before[y].hash != after[y].hash;
    if (!changed) return {MatchKind::Unchanged};

    const int maxShift = height - std::max(24, height / 5);
    const int stride = std::max(1, height / 1000);
    const int evidenceNeeded = std::min(5, std::max(2, changed / 5));
    int bestShift = 0, bestScore = 0, bestEvidence = 0;
    for (int shift = 1; shift <= maxShift; ++shift) {
        const int overlap = height - shift;
        const int inset = std::min(10, overlap / 12);
        int weight = 0, matched = 0, evidence = 0;
        for (int y = inset; y < overlap - inset; y += stride) {
            const auto& a = before[y + shift];
            const auto& b = after[y];
            const int amount = std::max(a.weight, b.weight);
            weight += amount;
            if (a.hash == b.hash) {
                matched += amount;
                evidence += amount > 1;
            }
        }
        if (evidence < evidenceNeeded) continue;
        const int score = matched * 1000 / weight;
        if (score > bestScore || (score == bestScore && evidence > bestEvidence)) {
            bestScore = score;
            bestEvidence = evidence;
            bestShift = shift;
        }
    }
    if (bestScore < 850) return {MatchKind::Unmatched};

    // The row search is sampled across the width. Verify its best seam with a
    // different sampling grid before appending any pixels.
    const int overlap = height - bestShift;
    const int padding = std::min(10, overlap / 12);
    int differing = 0, tested = 0;
    for (int y = padding; y < overlap - padding; y += 2) {
        const auto* first = previous + std::size_t(y + bestShift) * width;
        const auto* second = current + std::size_t(y) * width;
        for (int x = 5; x < width - 1; x += 7) {
            differing += ((first[x] ^ second[x]) & 0x00ffffffu) != 0;
            ++tested;
        }
    }
    if (tested && differing * 100 > tested * 6) return {MatchKind::Unmatched};
    return {MatchKind::Forward, bestShift};
}
