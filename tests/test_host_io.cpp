#include <map>
#include <stdexcept>
#include <string>

#include "map/heightfield_file.hpp"
#include "content/file_host_io.hpp"
#include "mow/sim/amount.hpp"
#include "mow/sim/trig.hpp"
#include "simulation/terrain.hpp"
#include "test_framework.hpp"
#include "util/host_io.hpp"

using namespace rts;

namespace {
void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

// A world with no disk: everything the rules code reads comes from this map.
class MemoryHost final : public HostIo {
public:
    std::map<std::string, std::string> files;
    std::string logged;
    std::optional<std::string> read_text(const std::string& path) override {
        const auto found = files.find(path);
        return found == files.end() ? std::nullopt : std::optional<std::string>(found->second);
    }
    bool write_text(const std::string& path, const std::string& text) override { files[path] = text; return true; }
    std::string data_path(const std::string& filename) override { return "memory/" + filename; }
    void log(const std::string& message) override { logged += message; }
};

// Puts the real file host back however the test ends.
struct RestoreFileHost {
    ~RestoreFileHost() { content::install_file_host_io(); }
};
}  // namespace

// What log_message takes. The build also tries to log a Fixed and an Amount and must fail
// (sim_cannot_log_fixed, sim_cannot_log_amount).
namespace {
enum class LogKind : unsigned char { ONE };
}  // namespace
static_assert(log_printable<int> && log_printable<unsigned long long> && log_printable<char> && log_printable<bool>);
static_assert(log_printable<float> && log_printable<decltype(1.0)> && log_printable<LogKind>);
static_assert(log_printable<const char*> && log_printable<char[8]> && log_printable<const void*> &&
              log_printable<decltype(nullptr)> && log_printable<const int&>);
static_assert(!log_printable<mow::sim::Fixed> && !log_printable<const mow::sim::Fixed&>);
static_assert(!log_printable<mow::sim::Amount> && !log_printable<mow::sim::Angle> && !log_printable<std::string>);

TEST(simulation_code_reads_writes_and_logs_only_through_the_host) {
    RestoreFileHost restore;
    MemoryHost memory;
    set_host_io(&memory);

    write_heightfield("virtual/field.json", 2, 2, {1.0f, 2.0f, 3.0f, 4.5f});
    check(memory.files.count("virtual/field.json") == 1, "terrain output went to the host, not to a file");
    const Heightfield field = read_heightfield("virtual/field.json");
    check(field.width == 2 && field.height == 2 && field.heights.size() == 4 && field.heights[3] == 4.5f,
          "terrain input came back from the host");

    bool missing_reported = false;
    try { read_heightfield("virtual/absent.json"); } catch (const std::runtime_error&) { missing_reported = true; }
    check(missing_reported, "a file the host does not have is reported as unavailable");

    log_message("tick %d of %s\n", 7, "test");
    check(memory.logged == "tick 7 of test\n", "diagnostics are delivered to the host");
}

TEST(with_no_host_installed_the_simulation_sees_an_empty_world) {
    RestoreFileHost restore;
    set_host_io(nullptr);
    check(!host_io().read_text("anything").has_value(), "reads find nothing");
    check(!host_io().write_text("anything", "x"), "writes fail");
    log_message("dropped");  // must not crash
    bool unavailable = false;
    try { read_heightfield("godot/project/scenarios/terrain.json"); } catch (const std::runtime_error&) { unavailable = true; }
    check(unavailable, "even a real file is unavailable until a host is installed");
}
