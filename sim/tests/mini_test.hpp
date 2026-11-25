#pragma once
// Minimal test registry for mow_sim. Tests are not part of the simulation, so
// they may use the full standard library (including <cmath> as an oracle).
#include <iostream>
#include <vector>

namespace mow::test {

struct Case {
    const char* name;
    void (*run)();
};

inline std::vector<Case>& registry() {
    static std::vector<Case> cases;
    return cases;
}
inline int& failure_count() {
    static int failures = 0;
    return failures;
}
inline int& check_count() {
    static int checks = 0;
    return checks;
}

struct Registrar {
    Registrar(const char* name, void (*run)()) { registry().push_back({name, run}); }
};

}  // namespace mow::test

#define MOW_TEST(name)                                          \
    static void name();                                         \
    static const ::mow::test::Registrar registrar_##name(#name, name); \
    static void name()

#define MOW_CHECK(condition)                                                              \
    do {                                                                                  \
        ++::mow::test::check_count();                                                     \
        if (!(condition)) {                                                               \
            ++::mow::test::failure_count();                                               \
            std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #condition "\n"; \
        }                                                                                 \
    } while (0)
