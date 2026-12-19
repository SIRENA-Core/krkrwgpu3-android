// Verifies that the Rust presenter creates its WGSL shader and mesh pipelines
// successfully on the active device backend. Any WGSL validation regression
// makes krwg_presenter_create() fail and prints the captured error detail.
#include "krwg.h"

#include <cstdio>
#include <vector>

int main()
{
    KrPresenter* presenter = krwg_presenter_create();
    if (!presenter)
    {
        char error[1024] = {};
        if (!krwg_last_error(error, sizeof(error)))
            std::snprintf(error, sizeof(error), "(no error detail)");
        std::fprintf(stderr, "wgpu_shader_contract: FAIL presenter create: %s\n", error);
        return 1;
    }
    char error[1024] = {};
    if (krwg_last_error(error, sizeof(error)))
    {
        krwg_presenter_destroy(presenter);
        std::fprintf(stderr, "wgpu_shader_contract: FAIL stale error: %s\n", error);
        return 1;
    }
    constexpr int w = 73, h = 37;
    const uint64_t target = krwg_target_create(presenter, w, h);
    if (!target)
    {
        krwg_presenter_destroy(presenter);
        std::fprintf(stderr, "wgpu_shader_contract: FAIL target create\n");
        return 1;
    }
    std::vector<uint8_t> src(static_cast<size_t>(w) * h * 4);
    std::vector<uint8_t> out(src.size(), 0);
    for (int y = 0; y < h; ++y)
    {
        for (int x = 0; x < w; ++x)
        {
            uint8_t* p = &src[(static_cast<size_t>(y) * w + x) * 4];
            p[0] = static_cast<uint8_t>(x * 3 + 7);
            p[1] = static_cast<uint8_t>(y * 5 + 11);
            p[2] = static_cast<uint8_t>((x + y) * 2);
            p[3] = 255;
        }
    }
    if (!krwg_target_upload(presenter, target, w, h, w * 4, src.data(), src.size()) ||
        !krwg_target_read(presenter, target, out.data(), out.size(), w * 4) ||
        out != src)
    {
        krwg_target_destroy(presenter, target);
        krwg_presenter_destroy(presenter);
        std::fprintf(stderr, "wgpu_shader_contract: FAIL target upload/read orientation\n");
        return 1;
    }
    krwg_target_destroy(presenter, target);
    krwg_presenter_destroy(presenter);
    std::puts("wgpu_shader_contract passed");
    return 0;
}
