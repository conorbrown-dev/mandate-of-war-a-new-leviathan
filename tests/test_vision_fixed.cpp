// The vision map in fixed-point (S19), checked cell by cell against the floating-point original,
// which is kept below as the reference.

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "mow/sim/rng.hpp"
#include "simulation/coord.hpp"
#include "simulation/vision_map.hpp"
#include "test_framework.hpp"
#include "fx.hpp"

using namespace rts;

namespace {

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

struct ReferenceVision {
    std::vector<uint8_t> ground_cells, sky_cells;
    std::vector<float> heights;
    float half_width = 0, half_height = 0;
    int width = 0, height = 0;

    ReferenceVision(float world_width, float world_height) {
        half_width = world_width * 0.5f;
        half_height = world_height * 0.5f;
        width = std::max(1, static_cast<int>(std::ceil(world_width / 100.0f)));
        height = std::max(1, static_cast<int>(std::ceil(world_height / 100.0f)));
        ground_cells.assign(static_cast<size_t>(width) * height, 0);
        sky_cells = ground_cells;
        heights.assign(static_cast<size_t>(width) * height, 0.0f);
    }
    template <typename F> void sample(F at) {
        for (int cy = 0; cy < height; ++cy)
            for (int cx = 0; cx < width; ++cx)
                heights[static_cast<size_t>(cy) * width + cx] =
                    at((static_cast<float>(cx) + 0.5f) * 100.0f - half_width, (static_cast<float>(cy) + 0.5f) * 100.0f - half_height);
    }
    int column(float x) const { return static_cast<int>(std::floor((x + half_width) / 100.0f)); }
    int row(float y) const { return static_cast<int>(std::floor((y + half_height) / 100.0f)); }
    bool inside(float x, float y) const { const int c = column(x), r = row(y); return c >= 0 && r >= 0 && c < width && r < height; }
    void mark(float x, float y) { if (inside(x, y)) ground_cells[static_cast<size_t>(row(y)) * width + column(x)] = 255; }
    float terrain(float x, float y) const {
        const float cp = std::clamp((x + half_width) / 100.0f - 0.5f, 0.0f, static_cast<float>(width - 1));
        const float rp = std::clamp((y + half_height) / 100.0f - 0.5f, 0.0f, static_cast<float>(height - 1));
        const int l = static_cast<int>(cp), t = static_cast<int>(rp), r = std::min(l + 1, width - 1), b = std::min(t + 1, height - 1);
        const float bx = cp - static_cast<float>(l), by = rp - static_cast<float>(t);
        const auto h = [this](int cx, int cy) { return heights[static_cast<size_t>(cy) * width + cx]; };
        const float upper = h(l, t) + (h(r, t) - h(l, t)) * bx, lower = h(l, b) + (h(r, b) - h(l, b)) * bx;
        return upper + (lower - upper) * by;
    }
    void reveal(float x, float y, float radius, float eye_height) {
        const int reach = static_cast<int>(std::ceil(radius / 100.0f));
        for (int cy = std::max(0, row(y) - reach); cy <= std::min(height - 1, row(y) + reach); ++cy) {
            const float dy = (static_cast<float>(cy) + 0.5f) * 100.0f - half_height - y;
            for (int cx = std::max(0, column(x) - reach); cx <= std::min(width - 1, column(x) + reach); ++cx) {
                const float dx = (static_cast<float>(cx) + 0.5f) * 100.0f - half_width - x;
                if (dx * dx + dy * dy <= radius * radius) sky_cells[static_cast<size_t>(cy) * width + cx] = 255;
            }
        }
        mark(x, y);
        const float eye = terrain(x, y) + eye_height;
        const int rays = std::max(12, static_cast<int>(std::ceil(radius / 100.0f * 9.5f)));
        const float turn = 6.2831853f / static_cast<float>(rays), tc = std::cos(turn), ts = std::sin(turn);
        float dir_x = 1.0f, dir_y = 0.0f;
        for (int ray = 0; ray < rays; ++ray) {
            float steepest = -1.0e9f;
            for (float d = std::min(75.0f, radius);; d = std::min(d + 75.0f, radius)) {
                const float sx = x + dir_x * d, sy = y + dir_y * d;
                if (!inside(sx, sy)) break;
                const float ground = terrain(sx, sy);
                if ((ground + 4.0f - eye) / d >= steepest) mark(sx, sy);
                steepest = std::max(steepest, (ground - eye) / d);
                if (d >= radius) break;
            }
            const float nx = dir_x * tc - dir_y * ts;
            dir_y = dir_x * ts + dir_y * tc;
            dir_x = nx;
        }
    }
};

// Hills and ridges: a few dozen random bumps, tall enough to hide what lies behind them.
struct Hills {
    std::vector<std::array<float, 4>> bumps;
    explicit Hills(mow::sim::Pcg32& rng, float extent, int count) {
        for (int i = 0; i < count; ++i) {
            bumps.push_back({static_cast<float>(rng.bounded(static_cast<uint32_t>(extent))) - extent / 2,
                             static_cast<float>(rng.bounded(static_cast<uint32_t>(extent))) - extent / 2,
                             static_cast<float>(200 + rng.bounded(1200)), static_cast<float>(10 + rng.bounded(240))});
        }
    }
    float operator()(float x, float y) const {
        float height = 0;
        for (const auto& b : bumps) {
            const float d = std::hypot(x - b[0], y - b[1]) / b[2];
            if (d < 1) height += b[3] * (1 - d) * (1 - d);
        }
        return height;
    }
};

// The sight grid asked and told in metres, as the floating-point original was.
VisionMap& configured(VisionMap& map, float width, float height) {
    map.configure(to_fixed(width), to_fixed(height));
    return map;
}
template <typename At> void sample(VisionMap& map, At at) {
    map.sample_terrain([&](Fixed x, Fixed y) { return to_fixed(at(to_coord(x), to_coord(y))); });
}
void reveal(VisionMap& map, FactionId side, float x, float y, float range, float eye) {
    map.reveal(side, fx_floor(x), fx_floor(y), to_fixed(range), to_fixed(eye));
}
bool seen_at(const VisionMap& map, FactionId side, float x, float y) { return map.visible(side, fx_floor(x), fx_floor(y)); }

}  // namespace

TEST(the_fixed_point_vision_map_sees_what_the_floating_point_one_saw) {
    mow::sim::Pcg32 rng(19, 1);
    size_t cells_seen = 0, ground_differ = 0, sky_differ = 0, observers = 0;
    for (int world = 0; world < 6; ++world) {
        const float extent = 12000.0f;
        const Hills hills(rng, extent, world == 0 ? 0 : 60);   // the first world is flat
        VisionMap fixed;
        configured(fixed, extent, extent);
        sample(fixed, [&](float x, float y) { return hills(x, y); });
        for (int i = 0; i < 60; ++i, ++observers) {
            const auto anywhere = [&] { return static_cast<float>(rng.bounded(11000 * 16)) / 16.0f - 5500.0f; };
            const float x = anywhere(), y = anywhere();
            const float radius = static_cast<float>(150 + rng.bounded(i % 6 == 0 ? 4650 : 900));
            const float eye = i % 5 == 0 ? 400.0f : 3.0f;   // some in the air, most on the ground
            fixed.clear();
            // (Every place here is a whole number of sixteenths, so rounding down changes nothing.)
            reveal(fixed, FactionId::ELITE_PRECISION, x, y, radius, eye);
            ReferenceVision reference(extent, extent);
            reference.sample([&](float px, float py) { return hills(px, py); });
            reference.reveal(x, y, radius, eye);
            for (int cy = 0; cy < fixed.height(); ++cy) {
                for (int cx = 0; cx < fixed.width(); ++cx) {
                    const size_t at = static_cast<size_t>(cy) * fixed.width() + cx;
                    const bool old_sees = reference.ground_cells[at] != 0;
                    const bool new_sees = fixed.cells(FactionId::ELITE_PRECISION)[at] != 0;
                    cells_seen += old_sees || new_sees ? 1 : 0;
                    ground_differ += old_sees != new_sees ? 1 : 0;
                    const float px = (static_cast<float>(cx) + 0.5f) * 100.0f - extent / 2;
                    const float py = (static_cast<float>(cy) + 0.5f) * 100.0f - extent / 2;
                    const bool sky = fixed.visible_in_sky(FactionId::ELITE_PRECISION, fx_floor(px), fx_floor(py));
                    sky_differ += sky != (reference.sky_cells[at] != 0) ? 1 : 0;
                }
            }
        }
    }
    std::cout << "  vision: " << observers << " observers, " << cells_seen << " cells seen, " << ground_differ
              << " ground cells differ, " << sky_differ << " sky cells differ\n";
    check(observers == 360 && cells_seen > 40000, "a real sample");
    // Rays now come straight from the trig tables, so a sample that falls within millimetres of a
    // cell edge or of a crest can land the other side of it. That must be rare.
    check(ground_differ * 200 < cells_seen, "fewer than one seen cell in two hundred differs");
    check(sky_differ * 10000 < cells_seen, "the sky circle differs only at its very edge, if at all");
}

TEST(on_flat_ground_a_sensor_sees_its_whole_circle_and_nothing_beyond) {
    VisionMap map;
    configured(map, 8000.0f, 8000.0f);
    sample(map, [](float, float) { return 0.0f; });
    const float x = 37.0f, y = -211.0f, radius = 1500.0f;
    reveal(map, FactionId::MASS_WARFARE, x, y, radius, 3.0f);
    int inside = 0;
    for (int cy = 0; cy < map.height(); ++cy) {
        for (int cx = 0; cx < map.width(); ++cx) {
            const float px = (static_cast<float>(cx) + 0.5f) * 100.0f - 4000.0f;
            const float py = (static_cast<float>(cy) + 0.5f) * 100.0f - 4000.0f;
            const float distance = std::hypot(px - x, py - y);
            const bool seen = seen_at(map, FactionId::MASS_WARFARE, px, py);
            if (distance < radius - 71.0f) { check(seen, "every cell well inside is seen: no gaps between rays"); ++inside; }
            if (distance > radius + 71.0f) check(!seen, "nothing well outside is seen");
            check(!seen_at(map, FactionId::ELITE_PRECISION, px, py), "and only by the side that is looking");
        }
    }
    check(inside > 600, "the circle really was checked");
}

TEST(vision_refuses_nonsense_without_marking_anything) {
    VisionMap map;
    configured(map, 2000.0f, 2000.0f);
    sample(map, [](float, float) { return 0.0f; });
    const float nan = std::nanf("");
    reveal(map, FactionId::ELITE_PRECISION, nan, 0.0f, 500.0f, 3.0f);
    reveal(map, FactionId::ELITE_PRECISION, 0.0f, 0.0f, nan, 3.0f);   // to_fixed calls it nothing
    reveal(map, FactionId::ELITE_PRECISION, 0.0f, 0.0f, -5.0f, 3.0f);
    reveal(map, FactionId::ELITE_PRECISION, 0.0f, 0.0f, 0.0f, 3.0f);
    map.reveal(FactionId::ELITE_PRECISION, Fixed::max(), Fixed::zero(), Fixed::from_int(500), Fixed::from_int(3));
    map.reveal(FactionId::ELITE_PRECISION, Fixed::zero(), Fixed::min(), Fixed::max(), Fixed::from_int(3));
    for (const uint8_t cell : map.cells(FactionId::ELITE_PRECISION)) check(cell == 0, "nothing marked");
    check(!seen_at(map, FactionId::ELITE_PRECISION, nan, 0.0f) && !seen_at(map, FactionId::ELITE_PRECISION, 1.0e30f, 0.0f),
          "no answer for a position that is not on the map");
    reveal(map, FactionId::ELITE_PRECISION, 950.0f, 950.0f, 600.0f, 3.0f);
    check(seen_at(map, FactionId::ELITE_PRECISION, 999.0f, 999.0f), "a sensor at the corner still works");
}

// A place 2^32 cells off the map is not on it. Its cell number was narrowed to 32 bits before it was
// compared, which brought it back round to a cell in view.
TEST(a_place_four_thousand_million_cells_away_is_not_on_the_sight_map) {
    VisionMap map;
    configured(map, 2000.0f, 2000.0f);
    sample(map, [](float, float) { return 0.0f; });
    reveal(map, FactionId::ELITE_PRECISION, 0.0f, 0.0f, 3000.0f, 3.0f);
    const float far = 429496729600.0f;   // 2^32 cells of 100 m, exactly
    check(seen_at(map, FactionId::ELITE_PRECISION, 0.0f, 0.0f), "the whole map is watched");
    check(!seen_at(map, FactionId::ELITE_PRECISION, far, 0.0f) && !seen_at(map, FactionId::ELITE_PRECISION, 0.0f, far),
          "and nothing that far away");
    check(!map.visible_in_sky(FactionId::ELITE_PRECISION, fx_floor(far), Fixed::zero()), "nor in its sky");
}
