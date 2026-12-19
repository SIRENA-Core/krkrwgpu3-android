// Minimal Catch2 entry point for the host plugin test binary.
#include <catch2/catch_session.hpp>

int main(int argc, char** argv)
{
    return Catch::Session().run(argc, argv);
}
