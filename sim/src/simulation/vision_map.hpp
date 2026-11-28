#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "data/balance_rules.hpp"
#include "ecs/components/factions.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/motion_math.hpp"

namespace mow::sim { class ByteWriter; }
namespace mow::sim { class ByteReader; }

namespace rts {

// What each faction can see right now. Rebuilt from scratch on every refresh, so
// ground stops being watched the moment nothing is looking at it.
//
// Ground is watched along sight lines over the terrain, so a ridge hides what is
// behind it. The sky layer ignores terrain: a plane over a hill can still be seen
// from the far side of that hill.
//
// Since S19 the heights are Fixed and all the geometry is Fixed or whole numbers: the sight rays'
// directions come from the trig tables (not from turning one ray into the next, which let error
// build up), and "is this ground above the crest in front of it" compares two slopes by
// cross-multiplying, with no division at all. A caller whose position is finer than Fixed rounds it
// down to ask what is seen there.
class VisionMap {
public:
    // Every field that can change what happens next, in a fixed order, for the
    // full-state hash and save files. See src/simulation/manager_state.cpp.
    void write(mow::sim::ByteWriter& out) const;
    // The mirror of write(): replaces this state from bytes. False (state unspecified, the
    // caller discards it) when the buffer is short or names something that cannot exist.
    bool read(mow::sim::ByteReader& in);
    // The sampled terrain heights, kept only when they are older than the terrain itself.
    void write_heights(mow::sim::ByteWriter& out) const;
    bool read_heights(mow::sim::ByteReader& in);

    static constexpr int kCellSize = 100;   // metres
    // The highest the ground, or an eye above it, can be either side of zero. The sight lines
    // compare slopes by multiplying a height by a distance in 64 bits, which holds to here (40 km of
    // difference by 40 km of reach, in 1/65536ths) and not far past. A saved height beyond is refused.
    static Fixed highest_ground() { return Fixed::from_int(20000); }
    static bool is_a_height(Fixed height) { return height >= -highest_ground() && height <= highest_ground(); }
    static constexpr size_t kFactions = 3;

    void configure(Fixed width, Fixed height) {
        half_width_ = width / Fixed::from_int(2);
        half_height_ = height / Fixed::from_int(2);
        width_ = std::max(1, cells_to_cover(width));
        height_ = std::max(1, cells_to_cover(height));
        const size_t cell_count = static_cast<size_t>(width_) * static_cast<size_t>(height_);
        for (auto& cells : cells_) cells.assign(cell_count, 0);
        for (auto& cells : sky_) cells.assign(cell_count, 0);
        heights_.assign(cell_count, Fixed::zero());
    }

    // Terrain is sampled once and again only when earthworks change it, because
    // sight lines read it far more often than the terrain changes.
    // height_at(x, y) is the ground's height at a cell's centre, as a Fixed.
    template <typename HeightAt>
    void sample_terrain(HeightAt height_at) {
        for (int cell_y = 0; cell_y < height_; ++cell_y) {
            const Fixed y = cell_centre(cell_y, half_height_);
            for (int cell_x = 0; cell_x < width_; ++cell_x) {
                heights_[cell_at(cell_x, cell_y)] = height_at(cell_centre(cell_x, half_width_), y);
            }
        }
    }

    void clear() {
        for (auto& cells : cells_) std::fill(cells.begin(), cells.end(), uint8_t{0});
        for (auto& cells : sky_) std::fill(cells.begin(), cells.end(), uint8_t{0});
    }

    // Marks what a sensor at (x, y), looking from eye_height above the ground, sees within range.
    // Nothing for a range of zero or less, or from a place absurdly far off the map.
    void reveal(FactionId faction, Fixed x, Fixed y, Fixed range, Fixed eye_height) {
        constexpr Fixed kFarthestPlace = Fixed::from_int(1000000000);
        if (cells_[index(faction)].empty() || range <= Fixed::zero() || mow::sim::abs(x) > kFarthestPlace ||
            mow::sim::abs(y) > kFarthestPlace) return;
        // No sensor sees farther than the largest map is wide, and the squares below rely on that.
        const Fixed radius = mow::sim::min(range, Fixed::from_int(40000));
        reveal_sky(faction, x, y, radius);
        auto& cells = cells_[index(faction)];
        mark(cells, x, y);
        const Fixed eye = terrain_height(x, y) + eye_height;
        // A ground target shows if this much of it clears the crest in front of it (balance.json).
        const Fixed clearance = balance_rules().sight.target_height;
        // Rays close enough together to touch every cell at the rim of the disc:
        // ceil(radius / cell * 9.5), in whole numbers.
        const int64_t per_ray = int64_t{2} * kCellSize * Fixed::kOneRaw;
        const int rays = static_cast<int>(std::max<int64_t>(12, (radius.raw() * 19 + per_ray - 1) / per_ray));
        const Fixed step = Fixed::from_int(kCellSize * 3 / 4);
        // The rays are walked in CELL units with 32 fraction bits: a step of 75 m is exactly
        // three quarters of a cell, so walking adds no error, and finding a sample's cell and its
        // place between cell centres takes only shifts.
        const int64_t origin_u = cells_q32(x + half_width_);
        const int64_t origin_v = cells_q32(y + half_height_);
        const int64_t width_q32 = int64_t{width_} << 32, height_q32 = int64_t{height_} << 32;
        for (int ray = 0; ray < rays; ++ray) {
            const mow::sim::Angle bearing = mow::sim::Angle::from_turn_fraction(static_cast<uint32_t>(ray), static_cast<uint32_t>(rays));
            const int64_t direction_x = mow::sim::cos(bearing).raw();
            const int64_t direction_y = mow::sim::sin(bearing).raw();
            const int64_t step_u = direction_x * (kThreeQuartersQ32 >> Fixed::kFractionBits);
            const int64_t step_v = direction_y * (kThreeQuartersQ32 >> Fixed::kFractionBits);
            // The steepest crest so far, as rise over run (run > 0). Nothing is hidden before the first.
            bool crest = false;
            int64_t crest_rise = 0, crest_run = 1;
            int64_t u = origin_u, v = origin_v;
            // From here on everything is raw whole numbers: kilometres at most, so nothing can
            // overflow and Fixed's saturation checks would only cost time on every sample.
            for (int64_t whole = step.raw();; whole += step.raw()) {
                const bool last = whole >= radius.raw();
                const int64_t distance = last ? radius.raw() : whole;
                if (whole <= radius.raw()) {
                    u += step_u;
                    v += step_v;
                } else {
                    // The rim, short of a whole step: a direction times a distance is in Q32.
                    u = origin_u + direction_x * radius.raw() / kCellSize;
                    v = origin_v + direction_y * radius.raw() / kCellSize;
                }
                // One unsigned compare each also catches the negative side.
                if (static_cast<uint64_t>(u) >= static_cast<uint64_t>(width_q32) ||
                    static_cast<uint64_t>(v) >= static_cast<uint64_t>(height_q32)) break;
                const int64_t above_eye = height_between_centres(u >> Fixed::kFractionBits, v >> Fixed::kFractionBits) - eye.raw();
                // rise / distance >= crest_rise / crest_run, with both runs positive. Heights are
                // kilometres at most and runs tens of kilometres: the products fit in 64 bits.
                if (!crest || (above_eye + clearance.raw()) * crest_run >= crest_rise * distance) {
                    cells[cell_at(static_cast<int>(u >> 32), static_cast<int>(v >> 32))] = 255;
                }
                if (!crest || above_eye * crest_run > crest_rise * distance) {
                    crest = true;
                    crest_rise = above_eye;
                    crest_run = distance;
                }
                if (last) break;
            }
        }
    }

    bool visible(FactionId faction, Fixed x, Fixed y) const { return read(cells_[index(faction)], x, y); }
    bool visible_in_sky(FactionId faction, Fixed x, Fixed y) const { return read(sky_[index(faction)], x, y); }

    const std::vector<uint8_t>& cells(FactionId faction) const { return cells_[index(faction)]; }
    int width() const { return width_; }
    int height() const { return height_; }

private:
    static size_t index(FactionId faction) { return static_cast<size_t>(faction); }

    // Where a cell on the map is stored. Neither number may be negative.
    size_t cell_at(int cell_x, int cell_y) const {
        return static_cast<size_t>(cell_y) * static_cast<size_t>(width_) + static_cast<size_t>(cell_x);
    }

    static int64_t floor_cells(Fixed offset) {
        constexpr int64_t cell = int64_t{kCellSize} * Fixed::kOneRaw;
        int64_t cells = offset.raw() / cell;
        if (offset.raw() % cell != 0 && offset.raw() < 0) --cells;
        return cells;
    }
    static int cells_to_cover(Fixed length) { return static_cast<int>(-floor_cells(-length)); }
    // difference * fraction (both raw, the fraction 0 to 65535), rounded to the nearest raw unit,
    // halves upward. Heights differ by kilometres at most, so the product fits easily.
    static int64_t part(int64_t difference, int64_t fraction) {
        return (difference * fraction + Fixed::kOneRaw / 2) >> Fixed::kFractionBits;
    }
    static constexpr int64_t kThreeQuartersQ32 = int64_t{3} << 30;
    // A distance in metres (Q16) as a number of cells with 32 fraction bits. Maps are tens of
    // kilometres, far from overflowing.
    static int64_t cells_q32(Fixed metres) { return metres.raw() * (int64_t{1} << Fixed::kFractionBits) / kCellSize; }
    static Fixed cell_centre(int cell, Fixed half) {
        return Fixed::from_int(int64_t{cell} * kCellSize + kCellSize / 2) - half;
    }

    int column(Fixed x) const { return static_cast<int>(floor_cells(x + half_width_)); }
    int row(Fixed y) const { return static_cast<int>(floor_cells(y + half_height_)); }
    // The cell numbers are compared before they are narrowed: narrowed first, a place absurdly far
    // off could come back round onto the map.
    bool inside(Fixed x, Fixed y) const {
        const int64_t cell_x = floor_cells(x + half_width_);
        const int64_t cell_y = floor_cells(y + half_height_);
        return cell_x >= 0 && cell_y >= 0 && cell_x < width_ && cell_y < height_;
    }

    bool read(const std::vector<uint8_t>& cells, Fixed x, Fixed y) const {
        if (cells.empty() || !inside(x, y)) return false;
        return cells[cell_at(column(x), row(y))] != 0;
    }

    void mark(std::vector<uint8_t>& cells, Fixed x, Fixed y) const {
        if (inside(x, y)) cells[cell_at(column(x), row(y))] = 255;
    }

    void reveal_sky(FactionId faction, Fixed x, Fixed y, Fixed radius) {
        auto& cells = sky_[index(faction)];
        const int reach = cells_to_cover(radius);
        const int center_x = column(x);
        const int center_y = row(y);
        // Squared distances in whole raw units, compared exactly. No cell tried is more than the
        // radius plus two cells away on either axis, so the squares fit in 64 bits.
        const uint64_t limit = motion::magnitude_of(radius) * motion::magnitude_of(radius);
        for (int cell_y = std::max(0, center_y - reach); cell_y <= std::min(height_ - 1, center_y + reach); ++cell_y) {
            const Fixed dy = cell_centre(cell_y, half_height_) - y;
            for (int cell_x = std::max(0, center_x - reach); cell_x <= std::min(width_ - 1, center_x + reach); ++cell_x) {
                const Fixed dx = cell_centre(cell_x, half_width_) - x;
                const uint64_t ax = motion::magnitude_of(dx), ay = motion::magnitude_of(dy);
                if (ax * ax + ay * ay <= limit) cells[cell_at(cell_x, cell_y)] = 255;
            }
        }
    }

    // Blended between cell centres. Reading the nearest cell turns slopes into
    // stairs, and each stair would hide the ground just above it.
    // (u, v) are in cells with 16 fraction bits, from the map's corner.
    int64_t height_between_centres(int64_t u, int64_t v) const {
        constexpr int64_t half = Fixed::kOneRaw / 2;
        const int64_t column_position = std::clamp<int64_t>(u - half, 0, int64_t{width_ - 1} << Fixed::kFractionBits);
        const int64_t row_position = std::clamp<int64_t>(v - half, 0, int64_t{height_ - 1} << Fixed::kFractionBits);
        const int left = static_cast<int>(column_position >> Fixed::kFractionBits);
        const int top = static_cast<int>(row_position >> Fixed::kFractionBits);
        const int right = std::min(left + 1, width_ - 1);
        const int bottom = std::min(top + 1, height_ - 1);
        const int64_t blend_x = column_position & (Fixed::kOneRaw - 1);
        const int64_t blend_y = row_position & (Fixed::kOneRaw - 1);
        const Fixed* upper_row = heights_.data() + cell_at(0, top);
        const Fixed* lower_row = heights_.data() + cell_at(0, bottom);
        const int64_t upper = upper_row[left].raw() + part(upper_row[right].raw() - upper_row[left].raw(), blend_x);
        const int64_t lower = lower_row[left].raw() + part(lower_row[right].raw() - lower_row[left].raw(), blend_x);
        return upper + part(lower - upper, blend_y);
    }
    Fixed terrain_height(Fixed x, Fixed y) const {
        return Fixed::from_raw(height_between_centres(cells_q32(x + half_width_) >> Fixed::kFractionBits,
                                                      cells_q32(y + half_height_) >> Fixed::kFractionBits));
    }

    std::array<std::vector<uint8_t>, kFactions> cells_{};
    std::array<std::vector<uint8_t>, kFactions> sky_{};
    std::vector<Fixed> heights_;
    Fixed half_width_;
    Fixed half_height_;
    int width_ = 0;
    int height_ = 0;
};

} // namespace rts
