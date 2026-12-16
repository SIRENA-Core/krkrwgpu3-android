#pragma once

#include <cstdint>

namespace krkrsdl3
{
struct OutputSize
{
    int logicalW = 0, logicalH = 0, pixelsW = 0, pixelsH = 0;
    bool Valid() const { return logicalW > 0 && logicalH > 0 && pixelsW > 0 && pixelsH > 0; }
    bool operator==(const OutputSize& other) const
    {
        return logicalW == other.logicalW && logicalH == other.logicalH &&
               pixelsW == other.pixelsW && pixelsH == other.pixelsH;
    }
};

struct OutputSnapshot
{
    uint64_t generation = 0;
    OutputSize size;
    bool drawable = false;
    int gameW = 0, gameH = 0, left = 0, top = 0;
    float scale = 0;

    // SDL finger coordinates are normalized. MainWindowLayer removes the
    // sprite offset and scale, so pass positions in the compositor's units.
    bool Map(uint64_t current, float x, float y, int& px, int& py) const
    {
        if (current != generation || !size.Valid() || scale <= 0 ||
            !(x >= 0 && x <= 1 && y >= 0 && y <= 1))
            return false;
        px = static_cast<int>(x * (drawable ? size.pixelsW : size.logicalW));
        py = static_cast<int>(y * (drawable ? size.pixelsH : size.logicalH));
        return true;
    }
};
} // namespace krkrsdl3
