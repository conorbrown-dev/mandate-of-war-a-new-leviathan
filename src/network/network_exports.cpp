// The extern "C" network entry points the GDExtension bridge links against.
// They moved here from simulation.cpp (migration step S5) so the simulation
// library no longer contains or knows about the network layer.
#include <cstdint>
#include <cstring>

#include "network/network_manager.hpp"
#include "simulation/simulation.hpp"

namespace {

// One network manager for the process, attached to the runtime simulation the
// first time anything needs it. It is created after the simulation, so it is
// destroyed before it.
rts::NetworkManager& network_manager() {
    static rts::NetworkManager manager;
    static const bool attached = [] {
        manager.set_simulation(rts::runtime_simulation());
        return true;
    }();
    (void)attached;
    return manager;
}

} // namespace

using namespace rts;

extern "C" {
    void network_send_visual_pack_handshake(const char* pack_id, uint32_t pack_version, const char* pack_hash) {
        if (!pack_id || !pack_hash) return;
        rts::ConnectionHandshake handshake{};
        handshake.protocol_version = rts::NETWORK_PROTOCOL_VERSION;
        handshake.visual_pack_version = pack_version;
        std::strncpy(reinterpret_cast<char*>(handshake.visual_pack_id), pack_id, rts::VISUAL_PACK_ID_LENGTH);
        std::strncpy(reinterpret_cast<char*>(handshake.visual_pack_hash), pack_hash, rts::VISUAL_PACK_HASH_LENGTH);
        network_manager().send_handshake(handshake);
    }

    void network_set_expected_visual_pack(const char* pack_id, uint32_t pack_version, const char* pack_hash) {
        if (!pack_id || !pack_hash) return;
        rts::ConnectionHandshake handshake{};
        handshake.protocol_version = rts::NETWORK_PROTOCOL_VERSION;
        handshake.visual_pack_version = pack_version;
        std::strncpy(reinterpret_cast<char*>(handshake.visual_pack_id), pack_id, rts::VISUAL_PACK_ID_LENGTH);
        std::strncpy(reinterpret_cast<char*>(handshake.visual_pack_hash), pack_hash, rts::VISUAL_PACK_HASH_LENGTH);
        network_manager().set_expected_handshake(handshake);
    }

    void network_update(float delta_ms) {
        network_manager().update(delta_ms);
    }
    
    void network_send_command(uint32_t tick, int entity_id, int cmd_type, float target_x, float target_y) {
        InputCommand cmd;
        cmd.tick_id = tick;
        cmd.player_id = static_cast<uint8_t>(entity_id);
        cmd.cmd_type = static_cast<uint8_t>(cmd_type);
        cmd.target_x = static_cast<uint16_t>(target_x);
        cmd.target_y = static_cast<uint16_t>(target_y);
        cmd.extra = 0;
        network_manager().send_command(cmd);
    }
    
    int network_receive_command(uint32_t* tick, int* entity_id, int* cmd_type, float* target_x, float* target_y) {
        InputCommand cmd;
        if (network_manager().receive_command(cmd)) {
            *tick = cmd.tick_id;
            *entity_id = static_cast<int>(cmd.player_id);
            *cmd_type = static_cast<int>(cmd.cmd_type);
            *target_x = static_cast<float>(cmd.target_x);
            *target_y = static_cast<float>(cmd.target_y);
            return 1;
        }
        return 0;
    }
    
    void network_set_remote_position(int entity_id, float x, float y) {
        network_manager().set_remote_position(static_cast<EntityId>(entity_id), x, y);
    }
    
    int network_get_remote_position(int entity_id, float* x, float* y) {
        return network_manager().get_remote_position(static_cast<EntityId>(entity_id), *x, *y);
    }
    
    uint64_t network_bytes_sent() {
        return network_manager().bytes_sent();
    }
    
    uint64_t network_bytes_received() {
        return network_manager().bytes_received();
    }
    
    uint32_t network_packets_sent() {
        return network_manager().packets_sent();
    }
    
    uint32_t network_packets_received() {
        return network_manager().packets_received();
    }
    
    float network_ping_ms() {
        return network_manager().ping_ms();
    }
    
    float network_jitter_ms() {
        return network_manager().jitter_ms();
    }
    
    float network_packet_loss_pct() {
        return network_manager().packet_loss_pct();
    }
    
    uint32_t network_packets_lost() {
        return network_manager().packets_lost();
    }
    
    void network_send_delta_snapshot(uint32_t snapshot_id) {
        network_manager().send_delta_snapshot(snapshot_id);
    }
    
    int network_receive_delta_snapshot(uint32_t* snapshot_data) {
        DeltaSnapshot* snapshot = reinterpret_cast<DeltaSnapshot*>(snapshot_data);
        return network_manager().receive_delta_snapshot(*snapshot) ? 1 : 0;
    }
}
