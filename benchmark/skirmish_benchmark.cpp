#include "content/file_host_io.hpp"
#include "content/skirmish.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include "../tests/fx.hpp"
#include "../tests/support/simulation_test_access.hpp"
using namespace rts;
int main(int argc, char** argv) {
    rts::content::install_file_host_io();
    try {
        // Optional: units per side, then sampled ticks. Defaults are the accepted G08 workload.
        const int units_per_side = argc > 1 ? std::stoi(argv[1]) : 500;
        const int tick_count = argc > 2 ? std::stoi(argv[2]) : 400;
        Simulation simulation; Skirmish match(simulation);
        if(!match.load("godot/project/scenarios/two_landmass_skirmish.json")) throw std::runtime_error(match.error());
        if(!test_access(simulation).production_manager().queue_unit(
                match.base(0), FactionId::ELITE_PRECISION, UnitType::ELITE_MAIN_BATTLE_TANK, rts::edge::clamped_fixed(-92.0f), rts::edge::clamped_fixed(0.0f))) {
            throw std::runtime_error("Benchmark production order rejected");
        }
        std::vector<EntityId> movers;
        for(int f=0;f<2;++f) for(int i=0;i<units_per_side;++i) {
            // Keep the engagement centered in the sea-lane approach and well
            // outside command-center weapons, while retaining actual movement,
            // target acquisition, projectiles, destruction, and production.
            const float x=(f==0?-1:1)*(70.0f+float(i%50)*0.35f);
            // Both columns are on their respective landmasses and converge
            // through the authored causeway at y=0.
            const float y=float(i/50-units_per_side/100);
            const auto id=test_access(simulation).create_unit_with_type(fx(x),fx(y),f==0?UnitType::ELITE_MAIN_BATTLE_TANK:UnitType::MASS_SWARM_TANK,static_cast<FactionId>(f));
            if(id<0) throw std::runtime_error("Benchmark unit spawn rejected");
            test_access(simulation).stop_unit(id); movers.push_back(id);
        }
        const auto initial=simulation.get_state();
        std::vector<double> samples;
        size_t moving_samples=0, projectile_samples=0, refused_orders=0;
        for(int tick=0;tick<tick_count;++tick) {
            // Stagger real authoritative ingress within the fixed 256-command budget.
            for(int index=tick*100;index<(tick+1)*100&&index<units_per_side*2;++index) {
                const int faction=index/units_per_side;
                if(simulation.issue_commands({movers[index]},static_cast<FactionId>(faction),CommandType::MOVE,
                    fx(faction==0?8.0f:-8.0f),fx(0))!=1) ++refused_orders; // large forces lose units before their staggered order
            }
            const auto start=std::chrono::steady_clock::now();
            // Deliberately advance the simulation rather than the match
            // controller: a benchmark needs the full fixed sample window,
            // whereas a legitimate command-center kill may end a real match
            // mid-sample. Terminal/match-result behavior is covered by
            // test_skirmish; this is the isolated active-workload evidence.
            simulation.step();
            const double elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            samples.push_back(elapsed);
            const auto state=simulation.get_state();
            if(std::any_of(state.velocities_x.begin(),state.velocities_x.end(),[](Fixed v){return v!=Fixed::zero();})) ++moving_samples;
            if(test_access(simulation).combat_manager().projectile_manager().active_count()>0) ++projectile_samples;
        }
        const auto final=simulation.get_state();
        std::cout << "Survivors by side: " << simulation.unit_count(FactionId::ELITE_PRECISION) << " / " << simulation.unit_count(FactionId::MASS_WARFARE) << " orders_refused=" << refused_orders << '\n';
        std::cout << "G08 workload diagnostics: initial=" << initial.entity_ids.size()
                  << " survivors=" << final.entity_ids.size() << " moving_ticks=" << moving_samples
                  << " projectile_ticks=" << projectile_samples
                  << " builds=" << test_access(simulation).production_manager().get_construction_count() << '\n';
        if(initial.entity_ids.size()<1000 || moving_samples<100 || projectile_samples==0 ||
            test_access(simulation).production_manager().get_construction_count()==0 || final.entity_ids.size()>=initial.entity_ids.size())
            throw std::runtime_error("Workload lacks required movement/combat/destruction/production");
        std::sort(samples.begin(),samples.end());
        const double average=std::accumulate(samples.begin(),samples.end(),0.0)/samples.size();
        std::cout << "G08 active skirmish: initial=" << initial.entity_ids.size() << " survivors=" << final.entity_ids.size()
                  << " ticks=" << samples.size() << " moving_ticks=" << moving_samples << " projectile_ticks=" << projectile_samples
                  << " builds=" << test_access(simulation).production_manager().get_construction_count() << '\n';
        std::cout << "ms/tick avg=" << average << " p50=" << samples[samples.size()/2]
                  << " p95=" << samples[samples.size()*95/100] << " max=" << samples.back() << '\n';
        if(samples.back()>50) throw std::runtime_error("Maximum tick exceeds 50 ms budget");
        return 0;
    } catch(const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
