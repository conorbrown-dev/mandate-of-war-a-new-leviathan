#include <iostream>

#include "mini_test.hpp"

int main() {
    int passed = 0;
    int failed = 0;
    for (const auto& test : mow::test::registry()) {
        const int before = mow::test::failure_count();
        test.run();
        if (mow::test::failure_count() == before) {
            ++passed;
            std::cout << "[PASS] " << test.name << "\n";
        } else {
            ++failed;
            std::cout << "[FAIL] " << test.name << "\n";
        }
    }
    std::cout << "\nChecks: " << mow::test::check_count() << "\n";
    std::cout << "Results: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
