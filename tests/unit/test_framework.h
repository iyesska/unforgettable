#pragma once

#include <cstdio>
#include <string>
#include <vector>

namespace uf::test {

struct TestCase {
    const char* name;
    void (*function)();
};

class Registry {
public:
    static Registry& Instance() {
        static Registry registry;
        return registry;
    }

    void Add(const char* name, void (*function)()) {
        cases.push_back({ name, function });
    }

    std::vector<TestCase> cases;
    int failures = 0;
    const char* current_test = "";
};

class Registrar {
public:
    Registrar(const char* name, void (*function)()) {
        Registry::Instance().Add(name, function);
    }
};

inline void ReportFailure(const char* file, int line, const char* expression) {
    Registry& registry = Registry::Instance();
    ++registry.failures;
    std::printf("  FAIL  %s  (%s:%d)\n", expression, file, line);
}

} // namespace uf::test

#define UF_TEST(name)                                                                              \
    static void uf_test_##name();                                                                  \
    static const ::uf::test::Registrar uf_registrar_##name(#name, &uf_test_##name);                \
    static void uf_test_##name()

#define UF_CHECK(expression)                                                                       \
    do {                                                                                           \
        if (!(expression)) {                                                                       \
            ::uf::test::ReportFailure(__FILE__, __LINE__, #expression);                            \
        }                                                                                          \
    } while (false)

#define UF_REQUIRE(expression)                                                                     \
    do {                                                                                           \
        if (!(expression)) {                                                                       \
            ::uf::test::ReportFailure(__FILE__, __LINE__, #expression);                            \
            return;                                                                                \
        }                                                                                          \
    } while (false)
