#include "data/balance_rules.hpp"

#include <stdexcept>

#include "data/definition_source.hpp"
#include "ecs/components/weapon.hpp"

namespace rts {

namespace {

// Notes the first figure that is unset or outside its limits. Every limit leaves out the value a
// figure starts at, so one check covers both.
class FigureCheck {
public:
    template <class Body>
    void group(const char* name, Body&& body) {
        const std::size_t before = path_.size();
        path_ += name;
        path_ += '.';
        body();
        path_.resize(before);
    }
    void length(const char* name, const Fixed& value, Fixed low, Fixed high) { require(name, value >= low && value <= high); }
    void amount(const char* name, const Amount& value, Amount low, Amount high) { require(name, value >= low && value <= high); }
    void ticks(const char* name, const std::uint32_t& value, std::uint32_t low, std::uint32_t high) {
        require(name, value >= low && value <= high);
    }
    void count(const char* name, const int& value, int low, int high) { require(name, value >= low && value <= high); }
    void unit(const char* name, const int& id, const UnitType& type) {
        require(name, id >= 0 && id <= 255 && static_cast<int>(type) == id);
    }
    void flag(const char*, const bool&) {}
    void angle(const char* name, const Fixed& radians, const mow::sim::Angle&, Fixed low, Fixed high) {
        length(name, radians, low, high);
    }
    // What one figure must be beside another.
    void order(const char* name, bool holds) { require(name, holds); }

    const std::string& fault() const { return fault_; }

private:
    void require(const char* name, bool holds) {
        if (!holds && fault_.empty()) fault_ = "balance figure " + path_ + name + " is missing or out of range";
    }
    std::string path_;
    std::string fault_;
};

}  // namespace

std::string balance_rules_fault(const BalanceRules& rules) {
    FigureCheck check;
    visit_figures(rules, check);
    check.order("movement.maximum_formation_spacing_m",
                rules.movement.minimum_formation_spacing <= rules.movement.maximum_formation_spacing);
    check.order("ports.service_health", rules.ports.service_health <= rules.ports.max_health);
    check.order("air.orbit_radius_max_m", rules.air.orbit_radius_min <= rules.air.orbit_radius_max);
    return check.fault();
}

const BalanceRules& balance_rules() {
    static const BalanceRules rules = [] {
        BalanceRules given = definition_source().balance();
        if (const std::string fault = balance_rules_fault(given); !fault.empty()) throw std::runtime_error(fault);
        return given;
    }();
    return rules;
}

Fixed default_weapon_ceiling() { return balance_rules().weapons.default_ceiling; }

}  // namespace rts
