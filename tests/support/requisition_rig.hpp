#pragma once
// A TEST FIXTURE: the requisition rules with the state they take kept beside them. It decides
// nothing. One made by itself holds its own state; one made for a match works on the match's.

#include <memory>
#include <vector>

#include "mow/sim/bytes.hpp"
#include "production/requisition_system.hpp"

namespace rts {

class RequisitionRig {
public:
    RequisitionRig() : own_(std::make_unique<RequisitionState>()), state_(own_.get()) {}
    explicit RequisitionRig(RequisitionState& state) : state_(&state) {}

    void add_requisition_order(FactionId faction, UnitType type, Fixed x, Fixed y, EntityId destination) {
        construction::add_requisition_order(*state_, faction, type, x, y, destination);
    }
    void update(const TerritorialControlManager& territory, std::uint32_t tick) {
        construction::requisition_system(*state_, territory, tick);
    }
    std::vector<RequisitionOrder>& orders() const { return state_->orders; }
    void write(mow::sim::ByteWriter& out) const { write_requisitions(out, *state_); }
    bool read(mow::sim::ByteReader& in) { return read_requisitions(in, *state_); }

private:
    std::unique_ptr<RequisitionState> own_;
    RequisitionState* state_;
};

}  // namespace rts
