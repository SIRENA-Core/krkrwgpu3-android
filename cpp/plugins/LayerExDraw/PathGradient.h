#ifndef PATH_GRADIENT_H_
#define PATH_GRADIENT_H_

#include <plutovg.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

// Rasterizes GDI+ BrushTypePathGradient polygon fills into a premultiplied
// ARGB32 plutovg surface. Colors are TJS/GDI+ 0xAARRGGBB values.
namespace path_gradient {

// A bounded surface keeps the RGBA surface plus the 1-byte coverage mask to at
// most 40 MiB (8 Mi pixels * 5 bytes). Work counts pixel scans and barycentric
// tests; edge extension only checks the antialias band around covered boundary
// pixels in a single pass over the coverage mask.
inline constexpr uint64_t kMaxSurfacePixels = 8ull * 1024ull * 1024ull;
inline constexpr uint64_t kMaxWorkUnits = 4ull * kMaxSurfacePixels;
inline constexpr int kMaxPoints = 8192;
inline constexpr int kEdgeExtensionBand = 2;

struct Limits
{
    uint64_t maxPixels = kMaxSurfacePixels;
    uint64_t maxWork = kMaxWorkUnits;
    int maxPoints = kMaxPoints;
};

inline bool withinLimits(uint64_t pixels, uint64_t work, const Limits& limits = Limits{})
{
    return pixels <= limits.maxPixels && work <= limits.maxWork;
}

struct Color
{
    // Premultiplied channels in [0, 255].
    float a, r, g, b;
};

inline Color premultiplyColor(uint32_t argb)
{
    float a = (float)((argb >> 24) & 0xFFu);
    float r = (float)((argb >> 16) & 0xFFu);
    float g = (float)((argb >> 8) & 0xFFu);
    float b = (float)(argb & 0xFFu);
    float scale = a / 255.0f;
    return { a, r * scale, g * scale, b * scale };
}

inline uint32_t packPremultiplied(const Color& color)
{
    float a = std::min(255.0f, std::max(0.0f, color.a));
    int ai = (int)std::lround(a);
    auto packChannel = [ai](float v) {
        int c = (int)std::lround(std::min((float)ai, std::max(0.0f, v)));
        return (uint32_t)std::min(ai, std::max(0, c));
    };
    uint32_t r = packChannel(color.r);
    uint32_t g = packChannel(color.g);
    uint32_t b = packChannel(color.b);
    return ((uint32_t)ai << 24) | (r << 16) | (g << 8) | b;
}

inline Color interpolateColor(const Color& c0, const Color& c1, const Color& c2, double w0,
                              double w1, double w2)
{
    return Color{
        (float)(c0.a * w0 + c1.a * w1 + c2.a * w2),
        (float)(c0.r * w0 + c1.r * w1 + c2.r * w2),
        (float)(c0.g * w0 + c1.g * w1 + c2.g * w2),
        (float)(c0.b * w0 + c1.b * w1 + c2.b * w2),
    };
}

struct Vec2
{
    double x, y;
};

struct Triangle
{
    Vec2 v0, v1, v2;
    Color c0, c1, c2;
    double minX, maxX, minY, maxY;
};

inline bool barycentric(const Vec2& p, const Vec2& a, const Vec2& b, const Vec2& c, double& w0,
                        double& w1, double& w2)
{
    double denom = (b.y - c.y) * (a.x - c.x) + (c.x - b.x) * (a.y - c.y);
    if (!std::isfinite(denom) || std::fabs(denom) < 1e-12)
        return false;
    w0 = ((b.y - c.y) * (p.x - c.x) + (c.x - b.x) * (p.y - c.y)) / denom;
    w1 = ((c.y - a.y) * (p.x - c.x) + (a.x - c.x) * (p.y - c.y)) / denom;
    w2 = 1.0 - w0 - w1;
    return true;
}

inline void clampWeights(double& w0, double& w1, double& w2)
{
    w0 = std::max(0.0, w0);
    w1 = std::max(0.0, w1);
    w2 = std::max(0.0, w2);
    double sum = w0 + w1 + w2;
    if (sum <= 1e-12)
    {
        w0 = 1.0;
        w1 = 0.0;
        w2 = 0.0;
        return;
    }
    w0 /= sum;
    w1 /= sum;
    w2 /= sum;
}

inline Triangle makeTriangle(const Vec2& v0, const Vec2& v1, const Vec2& v2, const Color& c0,
                             const Color& c1, const Color& c2)
{
    Triangle tri;
    tri.v0 = v0;
    tri.v1 = v1;
    tri.v2 = v2;
    tri.c0 = c0;
    tri.c1 = c1;
    tri.c2 = c2;
    tri.minX = std::min(v0.x, std::min(v1.x, v2.x));
    tri.maxX = std::max(v0.x, std::max(v1.x, v2.x));
    tri.minY = std::min(v0.y, std::min(v1.y, v2.y));
    tri.maxY = std::max(v0.y, std::max(v1.y, v2.y));
    return tri;
}

struct PixelBounds
{
    int x0 = 0, y0 = 0, x1 = -1, y1 = -1;

    uint64_t count() const
    {
        if (x0 > x1 || y0 > y1)
            return 0;
        return static_cast<uint64_t>(x1 - x0 + 1) * static_cast<uint64_t>(y1 - y0 + 1);
    }
};

inline int clampPixelCoord(double value, int limit)
{
    if (!(value > 0.0))
        return 0;
    if (value >= static_cast<double>(limit - 1))
        return limit - 1;
    return static_cast<int>(value);
}

inline PixelBounds trianglePixelBounds(const Triangle& tri, double originX, double originY,
                                       int width, int height)
{
    PixelBounds b;
    b.x0 = clampPixelCoord(std::floor(tri.minX - static_cast<double>(originX) - 0.5), width);
    b.x1 = clampPixelCoord(std::ceil(tri.maxX - static_cast<double>(originX) - 0.5), width);
    b.y0 = clampPixelCoord(std::floor(tri.minY - static_cast<double>(originY) - 0.5), height);
    b.y1 = clampPixelCoord(std::ceil(tri.maxY - static_cast<double>(originY) - 0.5), height);
    return b;
}

struct SurfaceDeleter
{
    void operator()(plutovg_surface_t* surface) const
    {
        if (surface)
            plutovg_surface_destroy(surface);
    }
};

// Returns nullptr for degenerate, oversized or over-budget input so callers can
// keep the existing radial fallback without retaining partial output.
inline plutovg_surface_t* createSurface(const float* pointXY, int pointCount,
                                        const uint32_t* surroundColors, int colorCount,
                                        const float* centerPointXY, bool hasCenterColor,
                                        uint32_t centerColor, double& originX, double& originY,
                                        const Limits& limits = Limits{})
{
    if (!pointXY || pointCount < 3 || pointCount > limits.maxPoints)
        return nullptr;

    double minX = pointXY[0], maxX = pointXY[0];
    double minY = pointXY[1], maxY = pointXY[1];
    if (!std::isfinite(minX) || !std::isfinite(minY))
        return nullptr;
    for (int i = 1; i < pointCount; ++i)
    {
        double x = pointXY[i * 2];
        double y = pointXY[i * 2 + 1];
        if (!std::isfinite(x) || !std::isfinite(y))
            return nullptr;
        minX = std::min(minX, x);
        maxX = std::max(maxX, x);
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);
    }
    if (centerPointXY &&
        (!std::isfinite(centerPointXY[0]) || !std::isfinite(centerPointXY[1])))
        return nullptr;

    double spanX = maxX - minX;
    double spanY = maxY - minY;
    if (!std::isfinite(spanX) || !std::isfinite(spanY) || spanX <= 0.0 || spanY <= 0.0)
        return nullptr;
    if (!std::isfinite(minX) || !std::isfinite(maxX) || !std::isfinite(minY) ||
        !std::isfinite(maxY) || std::fabs(minX) > 1e9 || std::fabs(maxX) > 1e9 ||
        std::fabs(minY) > 1e9 || std::fabs(maxY) > 1e9)
        return nullptr;
    if (spanX >= 32760.0 || spanY >= 32760.0)
        return nullptr;

    // Include a 1px margin so antialiased path borders never sample a transparent edge.
    int x0 = (int)std::floor(minX) - 1;
    int y0 = (int)std::floor(minY) - 1;
    int x1 = (int)std::ceil(maxX) + 1;
    int y1 = (int)std::ceil(maxY) + 1;
    long long widthLL = (long long)x1 - x0;
    long long heightLL = (long long)y1 - y0;
    if (widthLL <= 0 || heightLL <= 0 || widthLL >= 32768 || heightLL >= 32768)
        return nullptr;
    int width = (int)widthLL;
    int height = (int)heightLL;
    const uint64_t pixelCount = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixelCount > limits.maxPixels)
        return nullptr;

    originX = static_cast<double>(x0);
    originY = static_cast<double>(y0);

    std::vector<Color> colors((size_t)pointCount);
    if (surroundColors && colorCount > 0)
    {
        for (int i = 0; i < pointCount; ++i)
        {
            int ci = std::min(i, colorCount - 1);
            colors[(size_t)i] = premultiplyColor(surroundColors[ci]);
        }
    }
    else
    {
        Color fallback = hasCenterColor ? premultiplyColor(centerColor)
                                        : Color{ 255.0f, 0.0f, 0.0f, 0.0f };
        for (int i = 0; i < pointCount; ++i)
            colors[(size_t)i] = fallback;
    }

    bool useFan = pointCount != 3 || hasCenterColor;
    std::vector<Triangle> triangles;
    triangles.reserve(useFan ? (size_t)pointCount : 1);

    if (!useFan)
    {
        Vec2 p0{ pointXY[0], pointXY[1] };
        Vec2 p1{ pointXY[2], pointXY[3] };
        Vec2 p2{ pointXY[4], pointXY[5] };
        double denom = (p1.y - p2.y) * (p0.x - p2.x) + (p2.x - p1.x) * (p0.y - p2.y);
        if (!std::isfinite(denom) || std::fabs(denom) < 1e-12)
            return nullptr;
        triangles.push_back(makeTriangle(p0, p1, p2, colors[0], colors[1], colors[2]));
    }
    else
    {
        Vec2 center;
        if (centerPointXY)
        {
            center = Vec2{ centerPointXY[0], centerPointXY[1] };
        }
        else
        {
            double cx = 0.0, cy = 0.0;
            for (int i = 0; i < pointCount; ++i)
            {
                cx += pointXY[i * 2];
                cy += pointXY[i * 2 + 1];
            }
            center = Vec2{ cx / pointCount, cy / pointCount };
        }

        Color centerPremul;
        if (hasCenterColor)
        {
            centerPremul = premultiplyColor(centerColor);
        }
        else
        {
            centerPremul = Color{ 0.0f, 0.0f, 0.0f, 0.0f };
            for (int i = 0; i < pointCount; ++i)
            {
                centerPremul.a += colors[(size_t)i].a;
                centerPremul.r += colors[(size_t)i].r;
                centerPremul.g += colors[(size_t)i].g;
                centerPremul.b += colors[(size_t)i].b;
            }
            float inv = 1.0f / (float)pointCount;
            centerPremul.a *= inv;
            centerPremul.r *= inv;
            centerPremul.g *= inv;
            centerPremul.b *= inv;
        }

        for (int i = 0; i < pointCount; ++i)
        {
            int next = (i + 1) % pointCount;
            Vec2 a{ pointXY[i * 2], pointXY[i * 2 + 1] };
            Vec2 b{ pointXY[next * 2], pointXY[next * 2 + 1] };
            double denom = (a.y - b.y) * (center.x - b.x) + (b.x - a.x) * (center.y - b.y);
            if (!std::isfinite(denom) || std::fabs(denom) < 1e-12)
                continue;
            triangles.push_back(
                makeTriangle(center, a, b, centerPremul, colors[(size_t)i], colors[(size_t)next]));
        }
    }

    if (triangles.empty())
        return nullptr;

    std::vector<PixelBounds> bounds;
    bounds.reserve(triangles.size());
    uint64_t fillWork = 0;
    for (const Triangle& tri : triangles)
    {
        PixelBounds b = trianglePixelBounds(tri, originX, originY, width, height);
        uint64_t count = b.count();
        if (fillWork > limits.maxWork || count > limits.maxWork - fillWork)
            return nullptr;
        fillWork += count;
        bounds.push_back(b);
    }
    if (pixelCount > limits.maxWork)
        return nullptr;
    uint64_t work = pixelCount;
    if (fillWork > limits.maxWork - work)
        return nullptr;
    work += fillWork;

    std::unique_ptr<plutovg_surface_t, SurfaceDeleter> surface(
        plutovg_surface_create(width, height));
    if (!surface)
        return nullptr;

    unsigned char* data = plutovg_surface_get_data(surface.get());
    int stride = plutovg_surface_get_stride(surface.get());
    std::vector<unsigned char> covered(static_cast<size_t>(pixelCount), 0);

    // Fill pixels covered by each triangle.
    for (size_t ti = 0; ti < triangles.size(); ++ti)
    {
        const Triangle& tri = triangles[ti];
        const PixelBounds& pb = bounds[ti];
        for (int y = pb.y0; y <= pb.y1; ++y)
        {
            double py = (double)originY + y + 0.5;
            uint32_t* row = (uint32_t*)(data + (size_t)y * (size_t)stride);
            for (int x = pb.x0; x <= pb.x1; ++x)
            {
                double px = (double)originX + x + 0.5;
                double w0, w1, w2;
                if (!barycentric(Vec2{ px, py }, tri.v0, tri.v1, tri.v2, w0, w1, w2))
                    continue;
                if (w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9)
                    continue;
                clampWeights(w0, w1, w2);
                Color color = interpolateColor(tri.c0, tri.c1, tri.c2, w0, w1, w2);
                row[x] = packPremultiplied(color);
                covered[(size_t)y * (size_t)width + (size_t)x] = 1;
            }
        }
    }

    // Extend edge colors to the antialias band around covered boundary pixels in
    // a single scan over the coverage mask. Uncovered cells are marked (2) and
    // filled as soon as they are visited.
    const uint64_t triangleCount = static_cast<uint64_t>(triangles.size());
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const size_t index = (size_t)y * (size_t)width + (size_t)x;
            if (covered[index] != 1)
                continue;
            const bool boundary = x == 0 || x + 1 >= width || y == 0 || y + 1 >= height ||
                                  covered[index - 1] != 1 || covered[index + 1] != 1 ||
                                  covered[index - width] != 1 || covered[index + width] != 1;
            if (!boundary)
                continue;
            const int y0 = std::max(0, y - kEdgeExtensionBand);
            const int y1 = std::min(height - 1, y + kEdgeExtensionBand);
            const int x0 = std::max(0, x - kEdgeExtensionBand);
            const int x1 = std::min(width - 1, x + kEdgeExtensionBand);
            const uint64_t bandCells =
                static_cast<uint64_t>(y1 - y0 + 1) * static_cast<uint64_t>(x1 - x0 + 1);
            if (bandCells > limits.maxWork - work)
                return nullptr;
            work += bandCells;
            for (int ny = y0; ny <= y1; ++ny)
            {
                double py = (double)originY + ny + 0.5;
                uint32_t* row = (uint32_t*)(data + (size_t)ny * (size_t)stride);
                for (int nx = x0; nx <= x1; ++nx)
                {
                    const size_t nindex = (size_t)ny * (size_t)width + (size_t)nx;
                    if (covered[nindex] != 0)
                        continue;
                    covered[nindex] = 2;
                    if (triangleCount > limits.maxWork - work)
                        return nullptr;
                    work += triangleCount;
                    double px = (double)originX + nx + 0.5;
                    const Triangle* best = nullptr;
                    double bestMin = -1e300;
                    double bw0 = 1.0, bw1 = 0.0, bw2 = 0.0;
                    for (const Triangle& tri : triangles)
                    {
                        double w0, w1, w2;
                        if (!barycentric(Vec2{px, py}, tri.v0, tri.v1, tri.v2, w0, w1, w2))
                            continue;
                        double minW = std::min(w0, std::min(w1, w2));
                        if (minW > bestMin)
                        {
                            bestMin = minW;
                            best = &tri;
                            bw0 = w0;
                            bw1 = w1;
                            bw2 = w2;
                        }
                    }
                    if (best)
                    {
                        clampWeights(bw0, bw1, bw2);
                        row[nx] = packPremultiplied(
                            interpolateColor(best->c0, best->c1, best->c2, bw0, bw1, bw2));
                    }
                }
            }
        }
    }

    return surface.release();
}

} // namespace path_gradient

#endif // PATH_GRADIENT_H_
