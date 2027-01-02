// Standalone contract for PathGradient rasterization and resource limits.
#include "LayerExDraw/PathGradient.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

namespace
{
void Fail(const char* expr, const char* file, int line)
{
    std::fprintf(stderr, "PathGradientContract failed: %s:%d: %s\n", file, line, expr);
    std::exit(1);
}

#define CHECK(expr)                                                                    \
    do                                                                                 \
    {                                                                                  \
        if (!(expr))                                                                   \
            Fail(#expr, __FILE__, __LINE__);                                           \
    } while (0)

struct SurfaceDeleter
{
    void operator()(plutovg_surface_t* surface) const
    {
        if (surface)
            plutovg_surface_destroy(surface);
    }
};

using SurfacePtr = std::unique_ptr<plutovg_surface_t, SurfaceDeleter>;

uint32_t Pack(int a, int r, int g, int b)
{
    return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) |
           (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
}

void Channels(uint32_t pixel, int& a, int& r, int& g, int& b)
{
    a = static_cast<int>((pixel >> 24) & 0xffu);
    r = static_cast<int>((pixel >> 16) & 0xffu);
    g = static_cast<int>((pixel >> 8) & 0xffu);
    b = static_cast<int>(pixel & 0xffu);
}

uint32_t ReadPixel(plutovg_surface_t* surface, double originX, double originY, int x, int y)
{
    const int width = plutovg_surface_get_width(surface);
    const int height = plutovg_surface_get_height(surface);
    x = std::max(0, std::min(width - 1, x));
    y = std::max(0, std::min(height - 1, y));
    const int stride = plutovg_surface_get_stride(surface);
    const unsigned char* data = plutovg_surface_get_data(surface);
    uint32_t pixel = 0;
    std::memcpy(&pixel, data + static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4, 4);
    (void)originX;
    (void)originY;
    return pixel;
}

uint32_t SampleAt(plutovg_surface_t* surface, double originX, double originY, double x, double y)
{
    const int sx = static_cast<int>(std::floor(x - originX));
    const int sy = static_cast<int>(std::floor(y - originY));
    return ReadPixel(surface, originX, originY, sx, sy);
}

uint32_t ExpectedColor3(uint32_t c0, uint32_t c1, uint32_t c2, double w0, double w1, double w2)
{
    path_gradient::Color p0 = path_gradient::premultiplyColor(c0);
    path_gradient::Color p1 = path_gradient::premultiplyColor(c1);
    path_gradient::Color p2 = path_gradient::premultiplyColor(c2);
    return path_gradient::packPremultiplied(
        path_gradient::interpolateColor(p0, p1, p2, w0, w1, w2));
}

void TestMultiColorTriangle()
{
    const float points[] = {1.0f, 1.0f, 65.0f, 1.0f, 1.0f, 65.0f};
    const uint32_t colors[] = {0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu};
    double originX = 0.0, originY = 0.0;
    SurfacePtr surface(path_gradient::createSurface(points, 3, colors, 3, nullptr, false, 0,
                                                     originX, originY));
    CHECK(surface != nullptr);
    CHECK(originX == 0.0f);
    CHECK(originY == 0.0f);
    CHECK(plutovg_surface_get_width(surface.get()) == 66);
    CHECK(plutovg_surface_get_height(surface.get()) == 66);

    const uint32_t center = ReadPixel(surface.get(), originX, originY, 17, 17);
    CHECK(center == 0xFF7C4242u);
    const uint32_t expectedCenter = ExpectedColor3(0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu,
                                                   31.0 / 64.0, 16.5 / 64.0, 16.5 / 64.0);
    CHECK(center == expectedCenter);

    int a, r, g, b;
    Channels(ReadPixel(surface.get(), originX, originY, 1, 1), a, r, g, b);
    CHECK(a == 255);
    CHECK(r > g && r > b);
    Channels(ReadPixel(surface.get(), originX, originY, 65, 1), a, r, g, b);
    CHECK(a == 255);
    CHECK(g > r && g > b);
    // Antialias margin / outside-polygon pixels use nearest edge colors, but
    // pixels far outside the filled polygon stay transparent.
    Channels(ReadPixel(surface.get(), originX, originY, 0, 0), a, r, g, b);
    CHECK(a == 255);
    CHECK(ReadPixel(surface.get(), originX, originY, 65, 65) == 0u);
}

void TestLargeCoordinateOriginPrecision()
{
    const float x = 20000000.0f;
    const float y = 24000000.0f;
    const float points[] = {x, y, x + 8.0f, y, x, y + 8.0f};
    const uint32_t colors[] = {0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu};
    double originX = 0.0;
    double originY = 0.0;
    SurfacePtr surface(path_gradient::createSurface(points, 3, colors, 3, nullptr, false, 0,
                                                     originX, originY));
    CHECK(surface != nullptr);
    CHECK(originX == std::floor(static_cast<double>(x)) - 1.0);
    CHECK(originY == std::floor(static_cast<double>(y)) - 1.0);
    CHECK(plutovg_surface_get_width(surface.get()) == 10);
    CHECK(plutovg_surface_get_height(surface.get()) == 10);
}

void TestHsvFanAndCenterColor()
{
    constexpr int count = 6;
    const double cx = 64.0, cy = 64.0, radius = 60.0;
    float points[count * 2];
    uint32_t colors[count] = {0xFFFF0000u, 0xFFFFFF00u, 0xFF00FF00u,
                              0xFF00FFFFu, 0xFF0000FFu, 0xFFFF00FFu};
    for (int i = 0; i < count; ++i)
    {
        const double angle = i * (2.0 * M_PI / count);
        points[i * 2] = static_cast<float>(cx + radius * std::cos(angle));
        points[i * 2 + 1] = static_cast<float>(cy + radius * std::sin(angle));
    }
    double originX = 0.0, originY = 0.0;
    SurfacePtr surface(path_gradient::createSurface(points, count, colors, count, nullptr, false,
                                                     0, originX, originY));
    CHECK(surface != nullptr);

    // Without a center color the fan center averages the six HSV vertices.
    int a, r, g, b;
    Channels(SampleAt(surface.get(), originX, originY, cx, cy), a, r, g, b);
    CHECK(a == 255);
    CHECK(std::abs(r - 128) <= 4);
    CHECK(std::abs(g - 128) <= 4);
    CHECK(std::abs(b - 128) <= 4);

    // Each radial midpoint stays dominated by its vertex channel.
    for (int i = 0; i < count; ++i)
    {
        const double vx = points[i * 2];
        const double vy = points[i * 2 + 1];
        Channels(SampleAt(surface.get(), originX, originY, (cx + vx) * 0.5,
                          (cy + vy) * 0.5),
                 a, r, g, b);
        CHECK(a == 255);
        const int expected[count][3] = {
            {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 1, 1}, {0, 0, 1}, {1, 0, 1}};
        const int vals[3] = {r, g, b};
        for (int ch = 0; ch < 3; ++ch)
        {
            if (expected[i][ch])
                CHECK(vals[ch] > 140);
            else
                CHECK(vals[ch] < 115);
        }
    }

    // Explicit center point/color still wins over the averaged fan center.
    const float square[] = {1.0f, 1.0f, 80.0f, 1.0f, 80.0f, 80.0f, 1.0f, 80.0f};
    const uint32_t edgeColors[] = {0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFF00u};
    const float centerPoint[] = {40.0f, 40.0f};
    originX = originY = 0.0f;
    surface.reset(path_gradient::createSurface(square, 4, edgeColors, 4, centerPoint, true,
                                               0xFFFFFFFFu, originX, originY));
    CHECK(surface != nullptr);
    Channels(SampleAt(surface.get(), originX, originY, 40.0, 40.0), a, r, g, b);
    CHECK(a == 255 && r > 245 && g > 245 && b > 245);
    Channels(SampleAt(surface.get(), originX, originY, 2.0, 2.0), a, r, g, b);
    CHECK(a == 255 && r > 200 && r > g + 80 && r > b + 80);
}

void TestLargeHsvRings()
{
    constexpr int count = 360;
    const double cx = 400.0, cy = 400.0;
    uint32_t colors[count];
    for (int i = 0; i < count; ++i)
    {
        const double h = static_cast<double>(i) / count * 6.0;
        const int sector = static_cast<int>(h) % 6;
        const double f = h - std::floor(h);
        const double q = 1.0 - f;
        double r = 0.0, g = 0.0, b = 0.0;
        switch (sector)
        {
            case 0:
                r = 1.0;
                g = f;
                break;
            case 1:
                r = q;
                g = 1.0;
                break;
            case 2:
                g = 1.0;
                b = f;
                break;
            case 3:
                g = q;
                b = 1.0;
                break;
            case 4:
                r = f;
                b = 1.0;
                break;
            default:
                r = 1.0;
                b = q;
                break;
        }
        colors[i] = Pack(255, static_cast<int>(std::lround(r * 255.0)),
                         static_cast<int>(std::lround(g * 255.0)),
                         static_cast<int>(std::lround(b * 255.0)));
    }

    for (double radius : {256.0, 280.0, 300.0})
    {
        float ringPoints[count * 2];
        for (int i = 0; i < count; ++i)
        {
            const double angle = i * (2.0 * M_PI / count);
            ringPoints[i * 2] = static_cast<float>(cx + radius * std::cos(angle));
            ringPoints[i * 2 + 1] = static_cast<float>(cy + radius * std::sin(angle));
        }
        const auto start = std::chrono::steady_clock::now();
        double originX = 0.0, originY = 0.0;
        SurfacePtr surface(path_gradient::createSurface(ringPoints, count, colors, count, nullptr,
                                                        false, 0, originX, originY,
                                                        path_gradient::Limits{}));
        const auto elapsed = std::chrono::steady_clock::now() - start;
        CHECK(surface != nullptr);
        // Generous enough for low-end software devices while still catching
        // accidental O(pixels * triangles) extension scans.
        CHECK(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() < 5000);

        int a, r, g, b;
        Channels(SampleAt(surface.get(), originX, originY, cx, cy), a, r, g, b);
        CHECK(a == 255);
        CHECK(std::abs(r - 128) <= 8 && std::abs(g - 128) <= 8 && std::abs(b - 128) <= 8);
        Channels(SampleAt(surface.get(), originX, originY, cx + radius - 2.0, cy), a, r, g, b);
        CHECK(a == 255 && r > 200 && g < 55 && b < 55);
        // Pixels far outside the polygon stay transparent; only the AA band is filled.
        CHECK(ReadPixel(surface.get(), originX, originY, 0, 0) == 0u);
    }
}

void TestEdgeExtensionBand()
{
    const float points[] = {10.0f, 10.0f, 110.0f, 10.0f, 10.0f, 110.0f};
    const uint32_t colors[] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
    const float center[] = {10.0f, 10.0f};
    double originX = 0.0, originY = 0.0;
    SurfacePtr surface(path_gradient::createSurface(points, 3, colors, 3, center, true, 0xFFFFFFFFu,
                                                    originX, originY));
    CHECK(surface != nullptr);
    // Surface origin is (9, 9), so covered cells satisfy x + y <= 101. The 2px
    // Chebyshev band fills uncovered cells through x + y <= 104; farther cells
    // stay transparent.
    int a = 0, r = 0, g = 0, b = 0;
    Channels(ReadPixel(surface.get(), originX, originY, 40, 40), a, r, g, b);
    CHECK(a == 255 && r == 255 && g == 255 && b == 255);
    Channels(ReadPixel(surface.get(), originX, originY, 52, 52), a, r, g, b);
    CHECK(a == 255 && r == 255 && g == 255 && b == 255);
    CHECK(ReadPixel(surface.get(), originX, originY, 53, 53) == 0u);
    CHECK(ReadPixel(surface.get(), originX, originY, 100, 100) == 0u);
}

void TestDegenerateAndExtremeInputs()
{
    const uint32_t color = 0xFFFF0000u;
    double originX = 0.0, originY = 0.0;
    {
        const float collinear[] = {0.0f, 0.0f, 10.0f, 10.0f, 20.0f, 20.0f};
        CHECK(path_gradient::createSurface(collinear, 3, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
    }
    {
        const float same[] = {5.0f, 5.0f, 5.0f, 5.0f, 5.0f, 5.0f};
        CHECK(path_gradient::createSurface(same, 3, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
    }
    {
        const float fanLine[] = {0.0f, 0.0f, 10.0f, 10.0f, 20.0f, 20.0f, 30.0f, 30.0f};
        CHECK(path_gradient::createSurface(fanLine, 4, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
    }
    {
        const float points[] = {0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 10.0f};
        CHECK(path_gradient::createSurface(nullptr, 3, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
        CHECK(path_gradient::createSurface(points, 2, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
        const float nanPoint[] = {0.0f, 0.0f, std::numeric_limits<float>::quiet_NaN(), 0.0f,
                                  0.0f, 10.0f};
        CHECK(path_gradient::createSurface(nanPoint, 3, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
        const float infPoint[] = {0.0f, 0.0f, std::numeric_limits<float>::infinity(), 0.0f,
                                  0.0f, 10.0f};
        CHECK(path_gradient::createSurface(infPoint, 3, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
        const float nanCenter[] = {std::numeric_limits<float>::quiet_NaN(), 0.0f};
        const float pointsFan[] = {0.0f, 0.0f, 10.0f, 0.0f, 0.0f, 10.0f, 10.0f, 10.0f};
        CHECK(path_gradient::createSurface(pointsFan, 4, &color, 1, nanCenter, true, color,
                                           originX, originY) == nullptr);
        const float huge[] = {0.0f, 0.0f, 2000000000.0f, 0.0f, 0.0f, 10.0f};
        CHECK(path_gradient::createSurface(huge, 3, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
        const float wide[] = {0.0f, 0.0f, 32760.0f, 0.0f, 0.0f, 10.0f};
        CHECK(path_gradient::createSurface(wide, 3, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
    }
    {
        const int count = path_gradient::kMaxPoints + 1;
        std::vector<float> tooMany(static_cast<size_t>(count) * 2, 0.0f);
        for (int i = 0; i < count; ++i)
        {
            tooMany[i * 2] = static_cast<float>(i % 100);
            tooMany[i * 2 + 1] = static_cast<float>(i / 100);
        }
        CHECK(path_gradient::createSurface(tooMany.data(), count, &color, 1, nullptr, false, 0,
                                           originX, originY) == nullptr);
    }
}

void TestLimits()
{
    CHECK(path_gradient::withinLimits(path_gradient::kMaxSurfacePixels,
                                      path_gradient::kMaxWorkUnits));
    CHECK(!path_gradient::withinLimits(path_gradient::kMaxSurfacePixels + 1,
                                       path_gradient::kMaxWorkUnits));
    CHECK(!path_gradient::withinLimits(path_gradient::kMaxSurfacePixels,
                                       path_gradient::kMaxWorkUnits + 1));

    const uint32_t color = 0xFFFFFFFFu;
    double originX = 0.0, originY = 0.0;
    {
        // 3002x3002 > kMaxSurfacePixels; rejected before surface allocation.
        const float hugeArea[] = {0.0f, 0.0f, 3000.0f, 0.0f, 0.0f, 3000.0f};
        CHECK(path_gradient::createSurface(hugeArea, 3, &color, 1, nullptr, false, 0, originX,
                                           originY) == nullptr);
    }
    {
        // 1000 fan triangles each span most of the 502x502 surface because the
        // explicit center is far away: fillWork > kMaxWorkUnits, rejected early.
        constexpr int count = 1000;
        std::vector<float> points(count * 2);
        const double cx = 300.0, cy = 300.0, radius = 250.0;
        for (int i = 0; i < count; ++i)
        {
            const double angle = i * (2.0 * M_PI / count);
            points[i * 2] = static_cast<float>(cx + radius * std::cos(angle));
            points[i * 2 + 1] = static_cast<float>(cy + radius * std::sin(angle));
        }
        const float farCenter[] = {10000.0f, 10000.0f};
        CHECK(path_gradient::createSurface(points.data(), count, &color, 1, farCenter, true,
                                           color, originX, originY) == nullptr);
    }
    {
        // Small custom limits exercise exact pixel/work boundaries and cleanup
        // when the extension budget aborts after surface creation.
        const float tri[] = {1.0f, 1.0f, 8.0f, 1.0f, 1.0f, 8.0f};
        const uint32_t colors[] = {0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu};
        path_gradient::Limits pixelOk{81, 1000000, 3};
        SurfacePtr surface(path_gradient::createSurface(tri, 3, colors, 3, nullptr, false, 0,
                                                         originX, originY, pixelOk));
        CHECK(surface != nullptr);
        surface.reset();
        path_gradient::Limits pixelOver{80, 1000000, 3};
        CHECK(path_gradient::createSurface(tri, 3, colors, 3, nullptr, false, 0, originX,
                                           originY, pixelOver) == nullptr);
        path_gradient::Limits tooFewPoints{81, 1000000, 2};
        CHECK(path_gradient::createSurface(tri, 3, colors, 3, nullptr, false, 0, originX,
                                           originY, tooFewPoints) == nullptr);

        uint64_t minimalWork = 0;
        for (uint64_t limit = 162; limit <= 4096; ++limit)
        {
            path_gradient::Limits probe{81, limit, 3};
            SurfacePtr probeSurface(path_gradient::createSurface(tri, 3, colors, 3, nullptr,
                                                                  false, 0, originX, originY,
                                                                  probe));
            if (probeSurface)
            {
                minimalWork = limit;
                CHECK(path_gradient::withinLimits(81, limit, probe));
                probeSurface.reset();
                break;
            }
        }
        CHECK(minimalWork > 162);
        path_gradient::Limits workOver{81, minimalWork - 1, 3};
        CHECK(path_gradient::createSurface(tri, 3, colors, 3, nullptr, false, 0, originX,
                                           originY, workOver) == nullptr);
        path_gradient::Limits workOk{81, minimalWork, 3};
        SurfacePtr workSurface(path_gradient::createSurface(tri, 3, colors, 3, nullptr, false,
                                                             0, originX, originY, workOk));
        CHECK(workSurface != nullptr);
    }
}
} // namespace

int main()
{
    TestMultiColorTriangle();
    TestLargeCoordinateOriginPrecision();
    TestHsvFanAndCenterColor();
    TestLargeHsvRings();
    TestEdgeExtensionBand();
    TestDegenerateAndExtremeInputs();
    TestLimits();
    std::puts("PathGradientContract passed");
    return 0;
}
