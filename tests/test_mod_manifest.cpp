#include "test_framework.hpp"
#include "mod/mod_manifest.hpp"
#include "content_id/content_id.hpp"
#include "simulation/simulation.hpp"
#include "support/simulation_test_access.hpp"

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

TEST(mod_manifest_load_valid) {
    fs::path test_dir = fs::current_path() / "test_mods" / "test_mod_1";
    rts::ModManifestLoader loader;
    auto manifest_opt = loader.load_manifest(test_dir);
    
    if (!manifest_opt.has_value()) {
        throw std::runtime_error("Failed to load manifest");
    }
    
    const auto& manifest = manifest_opt.value();
    
    if (manifest.manifest_version != "1.0") {
        throw std::runtime_error("Wrong manifest version");
    }
    
    if (manifest.id != "test_mod_1") {
        throw std::runtime_error("Wrong mod ID");
    }
    
    if (manifest.name != "Test Mod 1") {
        throw std::runtime_error("Wrong mod name");
    }
    
    if (manifest.version != "1.2.3") {
        throw std::runtime_error("Wrong mod version");
    }
    
    if (manifest.dependencies.size() != 1) {
        throw std::runtime_error("Wrong dependency count");
    }
    
    if (manifest.dependencies[0].id != "base_content") {
        throw std::runtime_error("Wrong dependency ID");
    }
    
    if (manifest.dependencies[0].version_constraint != ">=1.0.0") {
        throw std::runtime_error("Wrong dependency version constraint");
    }
    
    if (manifest.units.size() != 1) {
        throw std::runtime_error("Wrong unit count");
    }
}

TEST(mod_manifest_validate) {
    rts::ModManifestLoader loader;
    
    rts::ModManifest valid_manifest;
    valid_manifest.manifest_version = "1.0";
    valid_manifest.id = "test_mod";
    valid_manifest.version = "1.0.0";
    
    if (!loader.validate_manifest(valid_manifest)) {
        throw std::runtime_error("Valid manifest should pass validation");
    }
    
    rts::ModManifest invalid_manifest;
    invalid_manifest.manifest_version = "1.0";
    invalid_manifest.version = "1.0.0";
    
    if (loader.validate_manifest(invalid_manifest)) {
        throw std::runtime_error("Invalid manifest should fail validation");
    }
}

TEST(mod_manifest_parse_dependency) {
    rts::ModManifestLoader loader;
    auto dep = loader.parse_dependency("- id: \"base_content\" version: \">=1.0.0\"");
    
    if (!dep.has_value()) {
        throw std::runtime_error("Failed to parse dependency");
    }
    
    if (dep->id != "base_content") {
        throw std::runtime_error("Wrong dependency ID");
    }
    
    if (dep->version_constraint != ">=1.0.0") {
        throw std::runtime_error("Wrong version constraint");
    }
}

TEST(mod_manifest_parse_content_entry) {
    rts::ModManifestLoader loader;
    auto entry = loader.parse_content_entry("- path: \"units/test_unit.json\" replace: false");
    
    if (!entry.has_value()) {
        throw std::runtime_error("Failed to parse content entry");
    }
    
    if (entry->path.string() != "units/test_unit.json") {
        throw std::runtime_error("Wrong path");
    }
    
    if (entry->replace != false) {
        throw std::runtime_error("Wrong replace flag");
    }
}

TEST(mod_manifest_version_check) {
    rts::ModManifestLoader loader;
    
    if (!loader.check_version_constraint("1.2.3", ">=1.0.0")) {
        throw std::runtime_error("Version 1.2.3 should satisfy >=1.0.0");
    }
    
    if (loader.check_version_constraint("0.9.0", ">=1.0.0")) {
        throw std::runtime_error("Version 0.9.0 should not satisfy >=1.0.0");
    }
}

TEST(mod_manifest_version_resolution) {
    rts::ModManifestLoader loader;
    
    if (!loader.check_version_constraint("1.2.3", ">=1.0.0")) {
        throw std::runtime_error("1.2.3 should satisfy >=1.0.0");
    }
    
    if (loader.check_version_constraint("0.9.0", ">=1.0.0")) {
        throw std::runtime_error("0.9.0 should not satisfy >=1.0.0");
    }
    
    if (!loader.check_version_constraint("1.0.0", ">=1.0.0")) {
        throw std::runtime_error("1.0.0 should satisfy >=1.0.0");
    }
    
    if (!loader.check_version_constraint("1.0.5", ">=1.0.0")) {
        throw std::runtime_error("1.0.5 should satisfy >=1.0.0");
    }
}

TEST(mod_manifest_dependency_resolution) {
    rts::ModManifestLoader loader;
    
    rts::ModManifest manifest;
    manifest.id = "dependent_mod";
    manifest.version = "1.0.0";
    manifest.manifest_version = "1.0";
    
    rts::Dependency dep;
    dep.id = "base_mod";
    dep.version_constraint = ">=1.0.0";
    manifest.dependencies.push_back(dep);
    
    if (!loader.validate_manifest(manifest)) {
        throw std::runtime_error("Manifest with dependencies should pass validation");
    }
    
    rts::Dependency invalid_dep;
    invalid_dep.id = "";
    invalid_dep.version_constraint = ">=1.0.0";
    rts::ModManifest invalid_manifest;
    invalid_manifest.id = "bad_mod";
    invalid_manifest.version = "1.0.0";
    invalid_manifest.manifest_version = "1.0";
    invalid_manifest.dependencies.push_back(invalid_dep);
    
    if (loader.validate_manifest(invalid_manifest)) {
        throw std::runtime_error("Manifest with empty dependency ID should fail validation");
    }
}

TEST(mod_manifest_load_mod) {
    fs::path test_dir = fs::current_path() / "test_mods" / "test_mod_1";
    rts::ModManager manager;

    if (manager.load_mod(test_dir)) {
        throw std::runtime_error("Mod with an unloaded dependency must be rejected");
    }
    if (manager.get_load_errors().empty()) {
        throw std::runtime_error("Missing dependency must produce a load error");
    }
    if (!manager.load_base_content(fs::current_path() / "test_mods" / "base_content")) {
        throw std::runtime_error("Failed to load base content");
    }
    if (!manager.load_mod(test_dir)) {
        throw std::runtime_error("Failed to load mod");
    }

    const fs::path incompatible_dir = fs::temp_directory_path() / "rts-incompatible-mod-manifest";
    fs::remove_all(incompatible_dir);
    fs::create_directories(incompatible_dir);
    {
        std::ofstream manifest(incompatible_dir / "manifest.yaml");
        manifest << "manifest_version: \"1.0\"\n";
        manifest << "id: \"requires_new_base\"\nversion: \"1.0.0\"\n";
        manifest << "dependencies:\n  - id: \"base_content\"\n    version: \">=2.0.0\"\n";
    }
    if (manager.load_mod(incompatible_dir)) {
        throw std::runtime_error("Mod with an incompatible dependency version must be rejected");
    }
    
    const auto& manifests = manager.get_loaded_manifests();
    if (manifests.size() != 2) {
        throw std::runtime_error("Expected base content plus one loaded mod");
    }
    if (manifests[1].id != "test_mod_1") {
        throw std::runtime_error("Wrong mod ID in loaded manifests");
    }
    if (manifests[1].units.size() != 1) {
        throw std::runtime_error("Wrong unit count in manifest");
    }
    
    if (manager.generated_units().size() != 1) {
        throw std::runtime_error("Expected one validated generated unit");
    }
    const auto& generated = manager.generated_units().front();
    if (generated.name != "test_mod_1_t1_heavy" || !fs::is_regular_file(generated.placeholder_mesh_path)) {
        throw std::runtime_error("Generated unit metadata was not loaded");
    }

    rts::Simulation simulation;
    const auto spawned = manager.spawn_generated_unit(simulation, generated.content.id, 0.0f, 0.0f,
                                                      rts::FactionId::MASS_WARFARE);
    if (!spawned.valid()) {
        throw std::runtime_error("Validated generated unit must be spawnable");
    }
    rts::Amount health;
    rts::Amount max_health;
    rts::FactionId faction = rts::FactionId::ELITE_PRECISION;
    if (!simulation.get_unit_health(spawned.id, health, max_health) || health != rts::Amount::from_int(150) || max_health != rts::Amount::from_int(150) ||
        !simulation.get_unit_faction_id(spawned.id, faction) || faction != rts::FactionId::MASS_WARFARE) {
        throw std::runtime_error("Spawned generated unit did not receive authored runtime data");
    }
}

TEST(mod_manifest_spawned_weapon_keeps_authored_stats) {
    const fs::path root = fs::temp_directory_path() / "rts-mod-weapon-stats";
    fs::remove_all(root);
    fs::create_directories(root / "units");
    {
        std::ofstream manifest(root / "manifest.yaml");
        manifest << "manifest_version: \"1.0\"\nid: \"weapon_stats\"\nversion: \"1.0.0\"\n";
        manifest << "units:\n  - path: \"units/gun.json\"\n    replace: false\n";
        std::ofstream unit(root / "units" / "gun.json");
        unit << R"({"id":"gun","health":100,"speed":2,"view_range":300,"attack_range":250,)"
             << R"("attack_damage":7,"attack_cooldown":3,"movement_type":"ground",)"
             << R"("placeholder_mesh":"gun.mesh.json"})";
        std::ofstream mesh(root / "units" / "gun.mesh.json");
        mesh << R"({"unit_id":"gun"})";
    }

    rts::ModManager manager;
    if (!manager.load_mod(root) || manager.generated_units().size() != 1) {
        throw std::runtime_error("Failed to load the weapon stats mod");
    }

    rts::Simulation simulation;
    const auto spawned = manager.spawn_generated_unit(simulation, manager.generated_units().front().content.id,
                                                      0.0f, 0.0f, rts::FactionId::MASS_WARFARE);
    const auto* weapon = rts::test_access(simulation).component_manager().get_component<rts::Weapon>(spawned.id);
    if (!weapon) {
        throw std::runtime_error("Spawned mod unit has no weapon");
    }
    if (weapon->damage != rts::Amount::from_int(7)) {
        throw std::runtime_error("Mod weapon damage is not the authored 7");
    }
    if (weapon->range != rts::Fixed::from_int(250)) {
        throw std::runtime_error("Mod weapon range is not the authored 250");
    }
    // 3 s is 61 ticks: the single-precision countdown the rules keep runs one over.
    if (weapon->reload_ticks != 61) {
        throw std::runtime_error("Mod weapon cooldown was not taken from attack_cooldown");
    }
    if (!weapon->hits_ground || weapon->hits_air || weapon->max_target_altitude != rts::default_weapon_ceiling()) {
        throw std::runtime_error("Mod weapon should keep the default ground-only targeting");
    }
}

TEST(mod_manifest_batch_loads_dependencies_in_stable_order) {
    const fs::path root = fs::current_path() / "test_mods";
    rts::ModManager manager;
    if (!manager.load_mod_batch({root / "test_mod_1", root / "base_content"})) {
        throw std::runtime_error("Batch loader should resolve a dependency provided later in input");
    }
    const auto& manifests = manager.get_loaded_manifests();
    if (manifests.size() != 2 || manifests[0].id != "base_content" || manifests[1].id != "test_mod_1") {
        throw std::runtime_error("Batch loader did not apply deterministic dependency order");
    }
}

TEST(mod_manifest_batch_failure_is_atomic) {
    const fs::path root = fs::temp_directory_path() / "rts-broken-mod-batch";
    fs::remove_all(root);
    fs::create_directories(root / "broken");
    {
        std::ofstream manifest(root / "broken" / "manifest.yaml");
        manifest << "manifest_version: \"1.0\"\nid: \"broken\"\nversion: \"1.0.0\"\n";
        manifest << "dependencies:\n  - id: \"base_content\"\n    version: \">=1.0.0\"\n";
        manifest << "units:\n  - path: \"units/missing.json\"\n    replace: false\n";
    }
    rts::ModManager manager;
    const fs::path base = fs::current_path() / "test_mods" / "base_content";
    if (manager.load_mod_batch({base, root / "broken"})) {
        throw std::runtime_error("Batch with a missing generated asset must fail");
    }
    if (!manager.get_loaded_manifests().empty() || !manager.generated_units().empty()) {
        throw std::runtime_error("Failed batch must not publish partial manager state");
    }
}
