// The merged range outline the game draws: presentation geometry in the bridge.
#include <cmath>
#include <stdexcept>
#include <vector>

#include "bridge/range_outline.hpp"
#include "test_framework.hpp"

namespace {

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

using rts::bridge::RangeCircle;
using rts::bridge::merged_range_outline;

double drawn_length(const rts::bridge::RangeOutline& outline) {
    double total = 0.0;
    for (std::size_t at = 0; at + 1 < outline.points.size(); at += 2) {
        total += std::hypot(outline.points[at].first - outline.points[at + 1].first,
                            outline.points[at].second - outline.points[at + 1].second);
    }
    return total;
}

}  // namespace

TEST(range_outline_merges_only_overlapping_circles) {
    const double ring = 2.0 * 3.14159265358979 * 100.0;
    const std::vector<RangeCircle> lone{{0, 0, 100, 64, -1}};
    check(std::abs(drawn_length(merged_range_outline(lone)) - ring) < 3.0, "a lone circle keeps its outline");
    const std::vector<RangeCircle> nested{{0, 0, 100, 64, -1}, {10, 5, 20, 32, -1}};
    check(std::abs(drawn_length(merged_range_outline(nested)) - ring) < 3.0, "a buried circle is not drawn");
    const std::vector<RangeCircle> pair{{0, 0, 100, 64, -1}, {120, 0, 100, 64, -1}};
    const double joined = drawn_length(merged_range_outline(pair));
    check(joined > ring && joined < 1.9 * ring, "overlapping arcs are removed");
    check(merged_range_outline(pair).tests == 2, "each circle is compared with the other once");
}

TEST(range_outline_draws_every_other_piece_of_a_dashed_circle_and_skips_empty_ones) {
    const std::vector<RangeCircle> dashed{{0, 0, 100, 48, 1}};
    check(merged_range_outline(dashed).points.size() == 48, "24 of 48 pieces are drawn");
    const std::vector<RangeCircle> empty{{0, 0, 0, 48, -1}, {0, 0, 100, 0, -1}};
    check(merged_range_outline(empty).points.empty(), "empty circles draw nothing");
    check(merged_range_outline({}).points.empty(), "no circles draw nothing");
}
