#include "test_framework.h"

#include <cstdio>

int main() {
    auto& registry = uf::test::Registry::Instance();
    std::printf("Unforgettable core tests: %zu cases\n\n", registry.cases.size());

    for (const auto& test : registry.cases) {
        registry.current_test = test.name;
        const int before = registry.failures;
        std::printf("[ RUN  ] %s\n", test.name);
        test.function();
        if (registry.failures == before) {
            std::printf("[ PASS ] %s\n", test.name);
        } else {
            std::printf("[ FAIL ] %s\n", test.name);
        }
    }

    std::printf("\n%d failure(s) across %zu cases.\n", registry.failures, registry.cases.size());
    return registry.failures == 0 ? 0 : 1;
}
