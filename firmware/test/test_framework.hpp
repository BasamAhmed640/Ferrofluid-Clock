#pragma once
/**
 * @file test_framework.hpp
 * @brief Lightweight zero-dependency C++17 unit test harness for host & CI verification.
 */

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <string>

namespace ftest {

struct TestCase {
    const char* name;
    void (*fn)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

inline int& failures() {
    static int f = 0;
    return f;
}

inline int& assertions() {
    static int a = 0;
    return a;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

#define TEST_CASE(NAME)                                           \
    static void test_##NAME();                                    \
    static ::ftest::Registrar reg_##NAME(#NAME, &test_##NAME);    \
    static void test_##NAME()

#define EXPECT_TRUE(EXPR)                                                                \
    do {                                                                                 \
        ++::ftest::assertions();                                                         \
        if (!(EXPR)) {                                                                   \
            ++::ftest::failures();                                                       \
            std::printf("  [FAIL] %s:%d: EXPECT_TRUE(%s)\n", __FILE__, __LINE__, #EXPR); \
        }                                                                                \
    } while (0)

#define EXPECT_FALSE(EXPR) EXPECT_TRUE(!(EXPR))

#define EXPECT_EQ(A, B)                                                                                    \
    do {                                                                                                   \
        ++::ftest::assertions();                                                                           \
        const auto _a = (A);                                                                               \
        const auto _b = (B);                                                                               \
        if (!(_a == _b)) {                                                                                 \
            ++::ftest::failures();                                                                         \
            std::printf("  [FAIL] %s:%d: EXPECT_EQ(%s, %s) got %lld vs %lld\n",                            \
                        __FILE__, __LINE__, #A, #B, static_cast<long long>(_a), static_cast<long long>(_b)); \
        }                                                                                                  \
    } while (0)

#define EXPECT_NEAR(A, B, TOL)                                                                             \
    do {                                                                                                   \
        ++::ftest::assertions();                                                                           \
        const double _a = static_cast<double>(A);                                                          \
        const double _b = static_cast<double>(B);                                                          \
        if (std::fabs(_a - _b) > static_cast<double>(TOL)) {                                               \
            ++::ftest::failures();                                                                         \
            std::printf("  [FAIL] %s:%d: EXPECT_NEAR(%s, %s, %g) got %.4f vs %.4f\n",                      \
                        __FILE__, __LINE__, #A, #B, static_cast<double>(TOL), _a, _b);                     \
        }                                                                                                  \
    } while (0)

inline int run_all(const char* suite_name) {
    std::printf("\n=== Suite: %s (%zu tests) ===\n", suite_name, registry().size());
    int passed = 0;
    for (const auto& tc : registry()) {
        const int before = failures();
        tc.fn();
        if (failures() == before) {
            ++passed;
            std::printf("  [PASS] %s\n", tc.name);
        } else {
            std::printf("  [FAIL] %s\n", tc.name);
        }
    }
    std::printf("Summary [%s]: %d/%zu passed, %d assertions, %d failures\n",
                suite_name, passed, registry().size(), assertions(), failures());
    return (failures() == 0) ? 0 : 1;
}

}  // namespace ftest
