#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <vector>

#include "krwg.h"

TEST_CASE("wgpu presenter initializes mesh pipelines and exposes error details",
          "[wgpu]") {
    KrPresenter* presenter = krwg_presenter_create();
    char error[1024] = {};
    if (!presenter) {
        krwg_last_error(error, sizeof(error));
        std::fprintf(stderr, "wgpu presenter create failed: %s\n", error);
    }
    REQUIRE(presenter != nullptr);
    REQUIRE_FALSE(krwg_last_error(error, sizeof(error)));

    constexpr int w = 73, h = 37;
    const uint64_t target = krwg_target_create(presenter, w, h);
    REQUIRE(target != 0);
    std::vector<uint8_t> src(static_cast<size_t>(w) * h * 4);
    std::vector<uint8_t> out(src.size(), 0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &src[(static_cast<size_t>(y) * w + x) * 4];
            p[0] = static_cast<uint8_t>(x * 3 + 7);
            p[1] = static_cast<uint8_t>(y * 5 + 11);
            p[2] = static_cast<uint8_t>((x + y) * 2);
            p[3] = 255;
        }
    }
    REQUIRE(krwg_target_upload(presenter, target, w, h, w * 4, src.data(), src.size()));
    REQUIRE(krwg_target_read(presenter, target, out.data(), out.size(), w * 4));
    REQUIRE(out == src);
    krwg_target_destroy(presenter, target);
    krwg_presenter_destroy(presenter);
}
