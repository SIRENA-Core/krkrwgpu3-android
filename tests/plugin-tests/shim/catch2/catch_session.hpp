// Minimal Catch::Session shim for ported kirikiroid2-web plugin tests.
#pragma once

#include "catch_test_macros.hpp"

namespace Catch {
struct Session {
    int run(int argc, char** argv) { return CatchShim::runAll(argc, argv); }
};
} // namespace Catch
