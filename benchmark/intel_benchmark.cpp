#include "content/file_host_io.hpp"
#include "simulation/simulation.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <vector>
#include "../tests/fx.hpp"
#include "../tests/support/simulation_test_access.hpp"
using namespace rts;
int main(int argc, char** argv) {
    rts::content::install_file_host_io();
    try {
        const bool intel = argc < 2 || std::stoi(argv[1]) != 0;
        Simulation sim; test_access(sim).configure_world_size(fx(40000),fx(40000)); sim.start(); test_access(sim).enable_ai(false);
        const auto a=test_access(sim).create_faction_base(FactionId::ELITE_PRECISION,fx(-10000),fx(-10000));
        const auto b=test_access(sim).create_faction_base(FactionId::MASS_WARFARE,fx(10000),fx(10000));
        std::vector<EntityId> ids; std::vector<float> before;
        for(int side=0;side<2;++side) for(int i=0;i<500;++i) {
            const float x=(side ? 1 : -1)*(130.0f+float(i%10)*12.0f);
            const float y=float(i/10)*15.0f;
            const auto id=test_access(sim).create_unit_with_type(fx(x),fx(y),side?UnitType::MASS_SWARM_TANK:UnitType::ELITE_MAIN_BATTLE_TANK,static_cast<FactionId>(side));
            if(id<0) throw std::runtime_error("spawn rejected");
            if(!intel) test_access(sim).component_manager().get_component<UnitData>(id)->intel_range=Fixed::zero();
            // Keep both sides active without closing to weapon range.
            test_access(sim).move_unit(id,fx(x),fx(y+500));
            ids.push_back(id); before.push_back(y);
        }
        test_access(sim).begin_match(a,b);
        std::vector<double> samples;
        bool contact=false;
        for(int i=0;i<100;++i) {
            const auto start=std::chrono::steady_clock::now(); sim.step();
            samples.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
            contact=contact||!sim.radar_contacts(FactionId::ELITE_PRECISION).empty();
        }
        int moved=0;for(size_t i=0;i<ids.size();++i) if(rts::edge::to_float(sim.get_unit_y(ids[i]))-before[i]>1) ++moved;
        if(moved<900 || contact!=intel) throw std::runtime_error("active movement/contact assertions failed");
        double total=0;for(double sample:samples) total+=sample;
        std::sort(samples.begin(),samples.end());
        std::cout<<"INTEL_BENCHMARK enabled="<<intel<<" live_moving_units="<<ids.size()<<" ticks=100 moved="<<moved
                 <<" contacts_observed="<<contact<<" average_ms="<<total/samples.size()<<" p95_ms="<<samples[94]<<" max_ms="<<samples.back()<<" hash="<<sim.state_hash()<<"\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
