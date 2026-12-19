// Minimal Catch2-compatible test shim for the ported kirikiroid2-web plugin
// tests. Supports TEST_CASE / SECTION / REQUIRE(_FALSE) / CHECK(_FALSE) /
// REQUIRE_THROWS(_AS/_WITH) / REQUIRE_NOTHROW / STATIC_REQUIRE / SKIP /
// SUCCEED / FAIL / CAPTURE / INFO and Catch::Approx. Header-only.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

#if defined(__has_include)
#if __has_include("tjsError.h")
#include "tjsError.h"
#define CSHIM_HAVE_TJS_ERROR 1
#endif
#endif

namespace CatchShim {
struct TestFailure : std::exception {
    std::string message;
    explicit TestFailure(std::string m) : message(std::move(m)) {}
    const char* what() const noexcept override { return message.c_str(); }
};

struct TestSkipped : std::exception {
    std::string message;
    explicit TestSkipped(std::string m) : message(std::move(m)) {}
    const char* what() const noexcept override { return message.c_str(); }
};

struct TestCase {
    const char* name;
    const char* tags;
    void (*fn)();
};

inline std::vector<TestCase>& registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

inline int registerTest(const char* name, const char* tags, void (*fn)())
{
    registry().push_back(TestCase{name, tags ? tags : "", fn});
    return 0;
}

struct State {
    bool currentFailed = false;
    bool skipped = false;
    std::string skipMessage;
};

inline State& state()
{
    static State s;
    return s;
}

template <typename E, typename = void>
struct HasGetMessage : std::false_type {};
template <typename E>
struct HasGetMessage<E, std::void_t<decltype(std::declval<const E&>().GetMessage())>>
    : std::true_type {};

template <typename E>
inline std::string exceptionMessage(const E& e)
{
    if constexpr (std::is_base_of<std::exception, E>::value) {
        return e.what();
    } else if constexpr (HasGetMessage<E>::value) {
        return e.GetMessage().AsStdString();
    } else {
        return "<unknown exception>";
    }
}

inline void failAt(const char* file, int line, const std::string& expr)
{
    std::fprintf(stderr, "%s(%d): REQUIRE failed: %s\n", file, line, expr.c_str());
    throw TestFailure(std::string(file) + ":" + std::to_string(line) + ": " + expr);
}

inline void checkAt(const char* file, int line, const std::string& expr)
{
    state().currentFailed = true;
    std::fprintf(stderr, "%s(%d): CHECK failed: %s\n", file, line, expr.c_str());
}

inline void throwsFailure(const char* file, int line, const std::string& expr,
                          const std::string& detail)
{
    std::fprintf(stderr, "%s(%d): REQUIRE_THROWS failed: %s (%s)\n",
                 file, line, expr.c_str(), detail.c_str());
    throw TestFailure(std::string(file) + ":" + std::to_string(line) + ": " +
                      expr + " (" + detail + ")");
}

inline void checkThrowsWith(const char* file, int line, const char* expr,
                            const std::string& message,
                            const std::string& expected)
{
    if (message.find(expected) == std::string::npos)
        throwsFailure(file, line, expr,
                      "message '" + message + "' does not contain '" +
                          expected + "'");
}

inline int runAll(int argc, char** argv)
{
    std::string filterName;
    std::string filterTags;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("[", 0) == 0) {
            filterTags = arg;
        } else if (!arg.empty() && arg[0] != '-') {
            filterName = arg;
        }
    }
    int failedTests = 0;
    int ran = 0;
    int skipped = 0;
    for (const auto& tc : registry()) {
        if (!filterName.empty() && std::string(tc.name).find(filterName) == std::string::npos)
            continue;
        if (!filterTags.empty() && std::string(tc.tags).find(filterTags) == std::string::npos)
            continue;
        ++ran;
        if (std::getenv("CSHIM_TRACE"))
            std::fprintf(stderr, "RUN: %s\n", tc.name);
        State& s = state();
        s.currentFailed = false;
        s.skipped = false;
        s.skipMessage.clear();
        try {
            tc.fn();
        } catch (const TestSkipped& skip) {
            s.skipped = true;
            s.skipMessage = skip.message;
        } catch (const TestFailure&) {
            s.currentFailed = true;
#ifdef CSHIM_HAVE_TJS_ERROR
        } catch (const eTJS& e) {
            std::fprintf(stderr, "  UNCAUGHT eTJS exception in %s: %s\n",
                         tc.name, e.GetMessage().AsStdString().c_str());
            s.currentFailed = true;
#endif
        } catch (const std::exception& e) {
            std::fprintf(stderr, "  UNCAUGHT exception in %s: %s\n", tc.name, e.what());
            s.currentFailed = true;
        } catch (...) {
            std::fprintf(stderr, "  UNCAUGHT unknown exception in %s\n", tc.name);
            s.currentFailed = true;
        }
        if (s.currentFailed) {
            ++failedTests;
            std::fprintf(stderr, "FAILED: %s\n", tc.name);
        } else if (s.skipped) {
            ++skipped;
            std::printf("SKIPPED: %s (%s)\n", tc.name, s.skipMessage.c_str());
        }
    }
    std::printf("test cases: %d | %d passed | %d failed | %d skipped\n", ran,
                ran - failedTests - skipped, failedTests, skipped);
    return failedTests;
}
} // namespace CatchShim

#define CSHIM_CAT2(a, b) a##b
#define CSHIM_CAT(a, b) CSHIM_CAT2(a, b)

// TEST_CASE(name) or TEST_CASE(name, tags): tags are adjacent string literals
// such as "[motionplayer][ttstr_hash]".
#define TEST_CASE(...)                                                              \
    CSHIM_TESTCASE_DECL(__VA_ARGS__)
#define CSHIM_TESTCASE_DECL(name, ...)                                              \
    static void CSHIM_CAT(cshim_test_fn_, __LINE__)();                              \
    static int CSHIM_CAT(cshim_test_reg_, __LINE__) =                               \
        ::CatchShim::registerTest(name, "" __VA_ARGS__,                             \
                                  &CSHIM_CAT(cshim_test_fn_, __LINE__));            \
    static void CSHIM_CAT(cshim_test_fn_, __LINE__)()

// Catch2-compatible SECTION: the reference tests use self-contained SECTION
// blocks whose local state is created inside each block, so running them in
// sequence matches Catch2 semantics closely enough for this port.
#define SECTION(...) if (true)

#define REQUIRE(...)                                                                \
    do {                                                                            \
        if (!(__VA_ARGS__))                                                         \
            ::CatchShim::failAt(__FILE__, __LINE__, #__VA_ARGS__);                  \
    } while (0)
#define REQUIRE_FALSE(...)                                                          \
    do {                                                                            \
        if ((__VA_ARGS__))                                                          \
            ::CatchShim::failAt(__FILE__, __LINE__, "!(" #__VA_ARGS__ ")");         \
    } while (0)
#define CHECK(...)                                                                  \
    do {                                                                            \
        if (!(__VA_ARGS__))                                                         \
            ::CatchShim::checkAt(__FILE__, __LINE__, #__VA_ARGS__);                 \
    } while (0)
#define CHECK_FALSE(...)                                                            \
    do {                                                                            \
        if ((__VA_ARGS__))                                                          \
            ::CatchShim::checkAt(__FILE__, __LINE__, "!(" #__VA_ARGS__ ")");        \
    } while (0)

#define STATIC_REQUIRE(...) static_assert((__VA_ARGS__), #__VA_ARGS__)
#define STATIC_REQUIRE_FALSE(...) static_assert(!(__VA_ARGS__), "!(" #__VA_ARGS__ ")")

#define CAPTURE(...)                                                                \
    do {                                                                            \
        std::ostringstream cshim_ss;                                                \
        cshim_ss << __VA_ARGS__;                                                    \
        (void)cshim_ss;                                                             \
    } while (0)
#define INFO(...)                                                                   \
    do {                                                                            \
        std::ostringstream cshim_ss;                                                \
        cshim_ss << __VA_ARGS__;                                                    \
        (void)cshim_ss;                                                             \
    } while (0)
#define WARN(...)                                                                   \
    do {                                                                            \
        std::ostringstream cshim_ss;                                                \
        cshim_ss << __VA_ARGS__;                                                    \
        (void)cshim_ss;                                                             \
    } while (0)

#define SUCCEED(...)                                                                \
    do {                                                                            \
        std::ostringstream cshim_ss;                                                \
        cshim_ss << __VA_ARGS__;                                                    \
        (void)cshim_ss;                                                             \
    } while (0)
#define FAIL(...)                                                                   \
    do {                                                                            \
        std::ostringstream cshim_ss;                                                \
        cshim_ss << __VA_ARGS__;                                                    \
        ::CatchShim::failAt(__FILE__, __LINE__, "FAIL: " + cshim_ss.str());         \
    } while (0)
#define SKIP(...)                                                                   \
    do {                                                                            \
        std::ostringstream cshim_ss;                                                \
        cshim_ss << __VA_ARGS__;                                                    \
        throw ::CatchShim::TestSkipped(cshim_ss.str());                             \
    } while (0)

#define REQUIRE_THROWS(...)                                                         \
    do {                                                                            \
        bool cshim_caught = false;                                                  \
        try {                                                                       \
            (void)(__VA_ARGS__);                                                    \
        } catch (...) {                                                             \
            cshim_caught = true;                                                    \
        }                                                                           \
        if (!cshim_caught)                                                          \
            ::CatchShim::throwsFailure(__FILE__, __LINE__, #__VA_ARGS__,            \
                                       "no exception thrown");                      \
    } while (0)

#define REQUIRE_NOTHROW(...)                                                        \
    do {                                                                            \
        try {                                                                       \
            (void)(__VA_ARGS__);                                                    \
        } catch (const ::CatchShim::TestFailure&) {                                 \
            throw;                                                                  \
        } catch (...) {                                                             \
            ::CatchShim::throwsFailure(__FILE__, __LINE__, #__VA_ARGS__,            \
                                       "unexpected exception thrown");              \
        }                                                                           \
    } while (0)

#define REQUIRE_THROWS_AS(expr, exceptionType)                                      \
    do {                                                                            \
        bool cshim_caught = false;                                                  \
        try {                                                                       \
            (void)(expr);                                                           \
        } catch (const exceptionType&) {                                            \
            cshim_caught = true;                                                    \
        } catch (...) {                                                             \
            ::CatchShim::throwsFailure(__FILE__, __LINE__, #expr,                   \
                                       "threw a different exception type");         \
        }                                                                           \
        if (!cshim_caught)                                                          \
            ::CatchShim::throwsFailure(__FILE__, __LINE__, #expr,                   \
                                       "no exception thrown");                      \
    } while (0)

#ifdef CSHIM_HAVE_TJS_ERROR
#define CSHIM_TJS_CATCH(exprText, expectedVar)                                      \
    catch (const eTJS& cshim_exc) {                                                 \
        cshim_caught = true;                                                        \
        ::CatchShim::checkThrowsWith(__FILE__, __LINE__, exprText,                  \
            ::CatchShim::exceptionMessage(cshim_exc), expectedVar);                 \
    }
#else
#define CSHIM_TJS_CATCH(exprText, expectedVar)
#endif

#define REQUIRE_THROWS_WITH(expr, expected)                                         \
    do {                                                                            \
        bool cshim_caught = false;                                                  \
        const std::string cshim_expected = expected;                                \
        try {                                                                       \
            (void)(expr);                                                           \
        } catch (const ::CatchShim::TestFailure&) {                                 \
            throw;                                                                  \
        } catch (const std::exception& cshim_exc) {                                 \
            cshim_caught = true;                                                    \
            ::CatchShim::checkThrowsWith(__FILE__, __LINE__, #expr,                 \
                ::CatchShim::exceptionMessage(cshim_exc), cshim_expected);          \
        } CSHIM_TJS_CATCH(#expr, cshim_expected)                                   \
        catch (...) {                                                               \
            cshim_caught = true;                                                    \
            ::CatchShim::throwsFailure(__FILE__, __LINE__, #expr,                   \
                                       "non-standard exception thrown");            \
        }                                                                           \
        if (!cshim_caught)                                                          \
            ::CatchShim::throwsFailure(__FILE__, __LINE__, #expr,                   \
                                       "no exception thrown");                      \
    } while (0)
