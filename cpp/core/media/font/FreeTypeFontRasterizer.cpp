#include "FreeTypeFontRasterizer.h"
#include "LayerBitmap.h"
#include "FreeTypeImp.h"
#include "TVPMsg.h"
#include "TVPFont.h"
#include "TVPSettings.h"

extern void TVPUninitializeFreeFont();
extern const ttstr& TVPGetDefaultFontName();
namespace
{
void ApplyRasterizationOptions(tFreeTypeFace* face, bool antialiased, bool hinting)
{
    if (antialiased)
    {
        face->ClearOption(TVP_FACE_OPTIONS_NO_ANTIALIASING);
    }
    else
    {
        face->SetOption(TVP_FACE_OPTIONS_NO_ANTIALIASING);
    }
    if (hinting)
    {
        face->ClearOption(TVP_FACE_OPTIONS_NO_HINTING);
        // face->SetOption( TVP_FACE_OPTIONS_FORCE_AUTO_HINTING );
    }
    else
    {
        face->SetOption(TVP_FACE_OPTIONS_NO_HINTING);
        // face->ClearOption( TVP_FACE_OPTIONS_FORCE_AUTO_HINTING );
    }
}

void SyncRasterizationOptions(tFreeTypeFace* target, const tFreeTypeFace* source)
{
    ApplyRasterizationOptions(target, !source->GetOption(TVP_FACE_OPTIONS_NO_ANTIALIASING),
                              !source->GetOption(TVP_FACE_OPTIONS_NO_HINTING));
}
} // namespace

void FreeTypeFontRasterizer::ApplyFallbackFace(tFreeTypeFace*& target, const ttstr& name)
{
    const auto height = Face->GetHeight();
    if (!target)
    {
        target = new tFreeTypeFace(name, 0);
        target->SetHeight(height);
    }
    else if (target->GetHeight() != height)
        target->SetHeight(height);
    constexpr auto styles = TVP_TF_ITALIC | TVP_TF_BOLD | TVP_TF_UNDERLINE | TVP_TF_STRIKEOUT;
    target->ClearOption(styles);
    target->SetOption(CurrentFont.Flags & styles);
}

template <typename Lookup> bool FreeTypeFontRasterizer::TryFallback(Lookup lookup)
{
    if (Face->GetFontName() != TVPGetDefaultFontName())
    {
        ApplyFallbackFace(FaceFallback, TVPGetDefaultFontName());
        SyncRasterizationOptions(FaceFallback, Face);
        if (lookup(FaceFallback))
            return true;
    }
    const auto& secondary = TVPGetSecondaryFontName();
    if (secondary.IsEmpty() || Face->GetFontName() == secondary)
        return false;
    ApplyFallbackFace(BundledFace, secondary);
    SyncRasterizationOptions(BundledFace, Face);
    return lookup(BundledFace);
}

FreeTypeFontRasterizer::FreeTypeFontRasterizer() : RefCount(0), Face(NULL), LastBitmap(NULL)
{
    AddRef();
}
FreeTypeFontRasterizer::~FreeTypeFontRasterizer()
{
    delete BundledFace;
    if (Face)
        delete Face;
    Face = NULL;
    if (FaceFallback)
    {
        delete FaceFallback;
        FaceFallback = nullptr;
    }
}
void FreeTypeFontRasterizer::AddRef()
{
    RefCount++;
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::Release()
{
    RefCount--;
    LastBitmap = NULL;
    if (RefCount == 0)
    {
        if (Face)
            delete Face;
        Face = NULL;
        if (FaceFallback)
        {
            delete FaceFallback;
            FaceFallback = nullptr;
        }
        delete this;
    }
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::ApplyFont(class tTVPNativeBaseBitmap* bmp, bool force)
{
    if (bmp != LastBitmap || force)
    {
        const auto& font = bmp->GetFont();
        ApplyFontAtHeight(font, TVPFontPixelHeight(font.Height));
        LastBitmap = bmp;
    }
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::ApplyFont(const tTVPFont& font)
{
    if (TVPSettings.font_scale != 1.0)
        LastBitmap = nullptr;
    ApplyFontAtHeight(font, TVPFontPixelHeight(font.Height));
}

void FreeTypeFontRasterizer::ApplyFontAtHeight(const tTVPFont& font, int height)
{
    CurrentFont = font;
    ttstr stdname = TVPGetBeingFont(font.Face);
    // TVP_FACE_OPTIONS_NO_ANTIALIASING
    // TVP_FACE_OPTIONS_NO_HINTING
    // TVP_FACE_OPTIONS_FORCE_AUTO_HINTING
    tjs_uint32 opt = 0;
    opt |= (font.Flags & TVP_TF_ITALIC) ? TVP_TF_ITALIC : 0;
    opt |= (font.Flags & TVP_TF_BOLD) ? TVP_TF_BOLD : 0;
    opt |= (font.Flags & TVP_TF_UNDERLINE) ? TVP_TF_UNDERLINE : 0;
    opt |= (font.Flags & TVP_TF_STRIKEOUT) ? TVP_TF_STRIKEOUT : 0;
    opt |= (font.Flags & TVP_TF_FONTFILE) ? TVP_FACE_OPTIONS_FILE : 0;
    bool recreate = false;
    if (Face)
    {
        if (Face->GetFontName() != stdname)
        {
            delete Face;
            Face = new tFreeTypeFace(stdname, opt);
            recreate = true;
        }
    }
    else
    {
        Face = new tFreeTypeFace(stdname, opt);
        recreate = true;
    }
    Face->SetHeight(height);
    if (recreate == false)
    {
        if (font.Flags & TVP_TF_ITALIC)
        {
            Face->SetOption(TVP_TF_ITALIC);
        }
        else
        {
            Face->ClearOption(TVP_TF_ITALIC);
        }
        if (font.Flags & TVP_TF_BOLD)
        {
            Face->SetOption(TVP_TF_BOLD);
        }
        else
        {
            Face->ClearOption(TVP_TF_BOLD);
        }
        if (font.Flags & TVP_TF_UNDERLINE)
        {
            Face->SetOption(TVP_TF_UNDERLINE);
        }
        else
        {
            Face->ClearOption(TVP_TF_UNDERLINE);
        }
        if (font.Flags & TVP_TF_STRIKEOUT)
        {
            Face->SetOption(TVP_TF_STRIKEOUT);
        }
        else
        {
            Face->ClearOption(TVP_TF_STRIKEOUT);
        }
    }
    LastBitmap = NULL;
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::GetTextExtent(tjs_wchar ch, tjs_int& w, tjs_int& h)
{
    if (Face)
    {
        tGlyphMetrics metrics;
        if (Face->GetGlyphSizeFromCharcode(ch, metrics) ||
            TryFallback([&](tFreeTypeFace* fallback)
                        { return fallback->GetGlyphSizeFromCharcode(ch, metrics); }))
        {
            w = metrics.CellIncX;
            h = metrics.CellIncY;
        }
        else
        {
            w = Face->GetHeight();
            h = w;
        }
    }
}
//---------------------------------------------------------------------------
tjs_int FreeTypeFontRasterizer::GetAscentHeight()
{
    if (Face)
        return Face->GetAscent();
    return 0;
}
//---------------------------------------------------------------------------
tTVPCharacterData* FreeTypeFontRasterizer::GetBitmap(const tTVPFontAndCharacterData& font,
                                                     tjs_int aofsx,
                                                     tjs_int aofsy)
{
    ApplyRasterizationOptions(Face, font.Antialiased, font.Hinting);
    tTVPCharacterData* data = Face->GetGlyphFromCharcode(font.Character);
    if (!data)
    {
        TryFallback([&](tFreeTypeFace* fallback)
        {
            data = fallback->GetGlyphFromCharcode(font.Character);
            if (data && fallback != Face)
                data->OriginY += Face->GetAscent() - fallback->GetAscent();
            return data != nullptr;
        });
    }
    if (data == NULL)
    {
        data = Face->GetGlyphFromCharcode(Face->GetDefaultChar());
    }
    if (data == NULL)
    {
        data = Face->GetGlyphFromCharcode(Face->GetFirstChar());
    }
    if (data == NULL)
    {
        TVPThrowExceptionMessage(TVPFontRasterizeError);
    }

    int cx = data->Metrics.CellIncX;
    int cy = data->Metrics.CellIncY;
    if (font.Font.Angle == 0)
    {
        data->Metrics.CellIncX = cx;
        data->Metrics.CellIncY = 0;
    }
    else if (font.Font.Angle == 2700)
    {
        data->Metrics.CellIncX = 0;
        data->Metrics.CellIncY = cx;
    }
    else
    {
        double angle = font.Font.Angle * (M_PI / 1800);
        data->Metrics.CellIncX = static_cast<tjs_int>(std::cos(angle) * cx);
        data->Metrics.CellIncY = static_cast<tjs_int>(-std::sin(angle) * cx);
    }

    data->Antialiased = font.Antialiased;
    data->FullColored = false;
    data->Blured = font.Blured;
    data->BlurWidth = font.BlurWidth;
    data->BlurLevel = font.BlurLevel;
    data->OriginX += aofsx; // for vertical text
                            //	data->OriginY += aofsy;

    // apply blur
    if (font.Blured)
        data->Blur(); // nasty ...
    return data;
}
//---------------------------------------------------------------------------
void FreeTypeFontRasterizer::GetGlyphDrawRect(std::vector<tjs_wchar> text, tTVPRect& area)
{
    // アンチエイリアスとヒンティングは有効にする
    Face->ClearOption(TVP_FACE_OPTIONS_NO_ANTIALIASING);
    Face->ClearOption(TVP_FACE_OPTIONS_NO_HINTING);

    area.left = area.top = area.right = area.bottom = 0;
    tjs_int offsetx = 0;
    tjs_int offsety = 0;
    tjs_uint len = text.size();
    for (tjs_uint i = 0; i < len; i++)
    {
        tjs_wchar ch = text[i];
        tjs_int ax, ay;
        tTVPRect rt(0, 0, 0, 0);
        bool result = Face->GetGlyphRectFromCharcode(rt, ch, ax, ay);
        if (!result)
            result = TryFallback([&](tFreeTypeFace* fallback)
            {
                if (!fallback->GetGlyphRectFromCharcode(rt, ch, ax, ay))
                    return false;
                if (fallback != Face)
                    rt.add_offsets(0, Face->GetAscent() - fallback->GetAscent());
                return true;
            });
        if (result == false)
            result = Face->GetGlyphRectFromCharcode(rt, Face->GetDefaultChar(), ax, ay);
        if (result == false)
            result = Face->GetGlyphRectFromCharcode(rt, Face->GetFirstChar(), ax, ay);
        if (result)
        {
            rt.add_offsets(offsetx, offsety);
            if (i != 0)
            {
                area.do_union(rt);
            }
            else
            {
                area = rt;
            }
        }
        offsetx += ax;
        offsety = 0;
    }
}
