// Link directly against the arm64 candidate. No Android UI or GL context required.
#include "../../cpp/core/render/krkrsdl3_stage.h"
#include <assert.h>
#include <stddef.h>

static int32_t begin(int32_t w, int32_t h, int32_t sw, int32_t sh, KrStageTarget* out)
{
    (void)w; (void)h; (void)sw; (void)sh; (void)out;
    return 0;
}
static void map(int32_t main, float rect[4]) { (void)main; (void)rect; }
static void finish(int32_t complete) { (void)complete; }
static void invalidate(void) {}

int main(void)
{
    const KrStageHost host = {KR_STAGE_V1, sizeof(KrStageHost), KR_STAGE_GLES3, KR_STAGE_RGBA8,
                              begin, map, finish, invalidate};
    KrStageHost bad = host;
    bad.version++;
    assert(!krkrsdl3_register_stage(&bad));
    bad = host;
    bad.size--;
    assert(!krkrsdl3_register_stage(&bad));
    bad = host;
    bad.backend++;
    assert(!krkrsdl3_register_stage(&bad));
    bad = host;
    bad.capabilities = 0;
    assert(!krkrsdl3_register_stage(&bad));
    bad = host;
    bad.finish = NULL;
    assert(!krkrsdl3_register_stage(&bad));
    assert(krkrsdl3_register_stage(&host));
    assert(!krkrsdl3_register_stage(&host));
    assert(krkrsdl3_register_stage(NULL));
    assert(krkrsdl3_register_stage(&host));
    assert(krkrsdl3_register_stage(NULL));
    return 0;
}
