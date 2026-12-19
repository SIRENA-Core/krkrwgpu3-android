#include "ncbind/ncbind.hpp"
#include "TVPGraphicsLoader.h"
#include "TVPMsg.h"
#include "UtilStreams.h"
#include "drawable.h"
#include "psdclass.h"

#include <cstring>
#include <string>

#ifndef BI_RGB
#define BI_RGB 0
#endif

// レイヤ画像を BMP に変換するためのローカル定義
// (旧 GraphicsLoaderIntf.h / LoadBMP.cpp 内の定義相当)
#pragma pack(push, 1)
struct TVP_WIN_BITMAPFILEHEADER {
    tjs_uint16 bfType;
    tjs_uint32 bfSize;
    tjs_uint16 bfReserved1;
    tjs_uint16 bfReserved2;
    tjs_uint32 bfOffBits;
};
struct TVP_WIN_BITMAPINFOHEADER {
    tjs_uint32 biSize;
    tjs_int biWidth;
    tjs_int biHeight;
    tjs_uint16 biPlanes;
    tjs_uint16 biBitCount;
    tjs_uint32 biCompression;
    tjs_uint32 biSizeImage;
    tjs_int biXPelsPerMeter;
    tjs_int biYPelsPerMeter;
    tjs_uint32 biClrUsed;
    tjs_uint32 biClrImportant;
};
#pragma pack(pop)

using namespace psd;

const auto BMPEXT = TJS_N(".bmp");

// ncb.typeconv: cast: enum->int
NCB_TYPECONV_CAST_INTEGER(psd::LayerType);
NCB_TYPECONV_CAST_INTEGER(psd::BlendMode);

static int convBlendMode(psd::BlendMode mode) {
    switch(mode) {
        case psd::BLEND_MODE_NORMAL: // 'norm' = normal
            return ltPsNormal;
        case psd::BLEND_MODE_DARKEN: // 'dark' = darken
            return ltPsDarken;
        case psd::BLEND_MODE_MULTIPLY: // 'mul ' = multiply
            return ltPsMultiplicative;
        case psd::BLEND_MODE_COLOR_BURN: // 'idiv' = color burn
            return ltPsColorBurn;
        case psd::BLEND_MODE_LINEAR_BURN: // 'lbrn' = linear burn
            return ltPsSubtractive;
        case psd::BLEND_MODE_LIGHTEN: // 'lite' = lighten
            return ltPsLighten;
        case psd::BLEND_MODE_SCREEN: // 'scrn' = screen
            return ltPsScreen;
        case psd::BLEND_MODE_COLOR_DODGE: // 'div ' = color dodge
            return ltPsColorDodge;
        case psd::BLEND_MODE_LINEAR_DODGE: // 'lddg' = linear dodge
            return ltPsAdditive;
        case psd::BLEND_MODE_OVERLAY: // 'over' = overlay
            return ltPsOverlay;
        case psd::BLEND_MODE_SOFT_LIGHT: // 'sLit' = soft light
            return ltPsSoftLight;
        case psd::BLEND_MODE_HARD_LIGHT: // 'hLit' = hard light
            return ltPsHardLight;
        case psd::BLEND_MODE_DIFFERENCE: // 'diff' = difference
            return ltPsDifference;
        case psd::BLEND_MODE_EXCLUSION: // 'smud' = exclusion
            return ltPsExclusion;
        case psd::BLEND_MODE_DISSOLVE: // 'diss' = dissolve
        case psd::BLEND_MODE_VIVID_LIGHT: // 'vLit' = vivid light
        case psd::BLEND_MODE_LINEAR_LIGHT: // 'lLit' = linear light
        case psd::BLEND_MODE_PIN_LIGHT: // 'pLit' = pin light
        case psd::BLEND_MODE_HARD_MIX: // 'hMix' = hard mix
        case psd::BLEND_MODE_DARKER_COLOR:
        case psd::BLEND_MODE_LIGHTER_COLOR:
        case psd::BLEND_MODE_SUBTRACT:
        case psd::BLEND_MODE_DIVIDE:
            // not supported;
            break;
    }
    return ltPsNormal;
}

namespace {
/**
 * PSD の UTF-16 文字列(std::wstring)を UTF-8 の std::string に変換する
 */
std::string wideToUtf8(const std::wstring &str) {
    std::string out;
    out.reserve(str.size() * 3);
    for(size_t i = 0; i < str.size(); ++i) {
        uint32_t cp = static_cast<uint32_t>(str[i]);
        if(cp >= 0xD800 && cp <= 0xDBFF && i + 1 < str.size()) {
            const uint32_t lo = static_cast<uint32_t>(str[i + 1]);
            if(lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if(cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else if(cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if(cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}
} // namespace

/**
 * C文字列処理用
 */
class NarrowString {
private:
    std::string _data;

public:
    explicit NarrowString(const ttstr &str) : _data(str.AsStdString()) {}

    const char *data() const { return _data.c_str(); }

    operator const char *() const { return _data.c_str(); }
};

/**
 * コンストラクタ
 */
PSD::PSD(iTJSDispatch2 *objthis) :
    objthis(objthis), pStream(nullptr), mStreamSize(0), mBufferPos(0),
    mBufferSize(0), storageStarted(false) {};

/**
 * デストラクタ
 */
PSD::~PSD() {
    clearData(); // ここで呼ばないと delete
                 // 時には親のほうでは仮想関数がよばれない
};

/**
 * インスタンス生成ファクトリ
 */
tjs_error PSD::factory(PSD **result, tjs_int numparams, tTJSVariant **params,
                       iTJSDispatch2 *objthis) {
    *result = new PSD(objthis);
    return TJS_S_OK;
}

/**
 * 生成時の自己オブジェクトを取得
 */
tTJSVariant PSD::getSelf() { return tTJSVariant(objthis, objthis); }

/**
 * PSD画像のロード
 * @param filename ファイル名
 * @return ロードに成功したら true
 */
bool PSD::load(const tjs_char *filename) {
    ttstr file = TVPGetPlacedPath(filename);
    if(!file.length()) {
        // 見つからなかったのでローカルパスとみなして読み込む
        psd::PSDFile::load(NarrowString(filename));
    } else {
        // ストリームとしてロード
        loadStream(file);
    }
    if(isLoaded) {
        addToStorage(filename);
    }
    return isLoaded;
}

void PSD::clearData() {
    removeFromStorage();
    layerIdIdxMap.clear();
    pathMap.clear();
    storageStarted = false;

    psd::PSDFile::clearData();
    clearStream();
}

/**
 * レイヤ番号が適切かどうか判定
 * @param no レイヤ番号
 */
void PSD::checkLayerNo(int no) {
    if(!isLoaded) {
        TVPThrowExceptionMessage(TJS_N("no data"));
    }
    if(no < 0 || no >= get_layer_count()) {
        TVPThrowExceptionMessage(TJS_N("not such layer"));
    }
}

/**
 * 名前の取得
 * @param layレイヤ情報
 */
ttstr PSD::layname(psd::LayerInfo &lay) {
    ttstr ret;
    if(!lay.layerNameUnicode.empty()) {
        ret = ttstr(wideToUtf8(lay.layerNameUnicode));
    } else {
        ret = ttstr(lay.layerName);
    }
    return ret;
}

/**
 * レイヤ種別の取得
 * @param no レイヤ番号
 * @return レイヤ種別
 */
int PSD::getLayerType(int no) {
    checkLayerNo(no);
    return (int)layerList[no].layerType;
}

/**
 * レイヤ名称の取得
 * @param no レイヤ番号
 * @return レイヤ種別
 */
ttstr PSD::getLayerName(int no) {
    checkLayerNo(no);
    return layname(layerList[no]);
}

/**
 * レイヤ情報の取得
 * @param no レイヤ番号
 * @return レイヤ情報が格納された辞書
 */
tTJSVariant PSD::getLayerInfo(int no) {
    checkLayerNo(no);
    psd::LayerInfo &lay = layerList[no];
    tTJSVariant result;
    ncbDictionaryAccessor dict;
    if(dict.IsValid()) {
#define SETPROP(dict, obj, prop) dict.SetValue(TJS_N(#prop), obj.prop)
        SETPROP(dict, lay, top);
        SETPROP(dict, lay, left);
        SETPROP(dict, lay, bottom);
        SETPROP(dict, lay, right);
        SETPROP(dict, lay, width);
        SETPROP(dict, lay, height);
        SETPROP(dict, lay, opacity);
        SETPROP(dict, lay, fill_opacity);
        bool mask = false;
        for(auto &channel : lay.channels) {
            if(channel.isMaskChannel()) {
                mask = true;
                break;
            }
        }
        dict.SetValue(TJS_N("mask"), mask);
        dict.SetValue(TJS_N("type"), convBlendMode(lay.blendMode));
        dict.SetValue(TJS_N("layer_type"), lay.layerType);
        dict.SetValue(TJS_N("blend_mode"), lay.blendMode);
        dict.SetValue(TJS_N("visible"), lay.isVisible());
        dict.SetValue(TJS_N("name"), layname(lay));

        // additional information
        SETPROP(dict, lay, clipping);
        dict.SetValue(TJS_N("layer_id"), lay.layerId);
        dict.SetValue(TJS_N("obsolete"), lay.isObsolete());
        dict.SetValue(TJS_N("transparency_protected"),
                      lay.isTransparencyProtected());
        dict.SetValue(TJS_N("pixel_data_irrelevant"),
                      lay.isPixelDataIrrelevant());

        // レイヤーカンプ
        if(!lay.layerComps.empty()) {
            ncbDictionaryAccessor compDict;
            if(compDict.IsValid()) {
                for(auto &layerComp : lay.layerComps) {
                    ncbDictionaryAccessor tmp;
                    if(tmp.IsValid()) {
                        psd::LayerCompInfo &comp = layerComp.second;
                        tmp.SetValue(TJS_N("id"), comp.id);
                        tmp.SetValue(TJS_N("offset_x"), comp.offsetX);
                        tmp.SetValue(TJS_N("offset_y"), comp.offsetY);
                        tmp.SetValue(TJS_N("enable"), comp.isEnabled);
                        compDict.SetValue((tjs_int32)comp.id,
                                          tmp.GetDispatch());
                    }
                }
                dict.SetValue(TJS_N("layer_comp"), compDict.GetDispatch());
            }
        }

        // SETPROP(dict, lay, adjustment_valid); //
        // 調整レイヤーかどうか？レイヤタイプで判別可能 SETPROP(dict,
        // lay, fill_opacity); SETPROP(dict, lay, layer_name_id);
        // SETPROP(dict, lay, layer_version); SETPROP(dict, lay,
        // blend_clipped); SETPROP(dict, lay, blend_interior);
        // SETPROP(dict, lay, knockout); SETPROP(dict, lay,
        // transparency); // lspf(protection)のもの SETPROP(dict, lay,
        // composite); SETPROP(dict, lay, position_respectively);
        // SETPROP(dict, lay, sheet_color); SETPROP(dict, lay,
        // reference_point_x); //
        // 塗りつぶしレイヤ（パターン）のオフセット SETPROP(dict, lay,
        // reference_point_y); //
        // 塗りつぶしレイヤ（パターン）のオフセット SETPROP(dict, lay,
        // transparency_shapes_layer); SETPROP(dict, lay,
        // layer_mask_hides_effects); SETPROP(dict, lay,
        // vector_mask_hides_effects); SETPROP(dict, lay,
        // divider_type); SETPROP(dict, lay, divider_blend_mode);

        // group layer はスクリプト側では layer_id
        // 参照で引くようにする
        if(lay.parent != nullptr)
            dict.SetValue(TJS_N("group_layer_id"), lay.parent->layerId);

        result = dict;
    }

    return result;
}

/**
 * レイヤデータの読み出し(内部処理)
 * @param layer 読み出し先レイヤ
 * @param no レイヤ番号
 * @param imageMode イメージモード
 */
void PSD::_getLayerData(tTJSVariant layer, int no, psd::ImageMode imageMode) {
    if(layer.Type() != tvtObject ||
       layer.AsObjectNoAddRef()->IsInstanceOf(0, 0, 0, TJS_N("Layer"),
                                               nullptr) != TJS_S_TRUE) {
        TVPThrowExceptionMessage(TJS_N("not layer"));
    }
    checkLayerNo(no);

    psd::LayerInfo &lay = layerList[no];
    psd::LayerMask &mask = lay.extraData.layerMask;

    if(lay.layerType != psd::LAYER_TYPE_NORMAL &&
       !(lay.layerType == psd::LAYER_TYPE_FOLDER &&
         imageMode == psd::IMAGE_MODE_MASK)) {
        TVPThrowExceptionMessage(TJS_N("invalid layer type"));
    }

    int left, top, width, height, opacity, fill_opacity, type;

    bool dummyMask = false;
    if(imageMode == psd::IMAGE_MODE_MASK) {
        left = mask.left;
        top = mask.top;
        width = mask.width;
        height = mask.height;
        opacity = 255;
        fill_opacity = 255;
        type = ltPsNormal;
        if(width == 0 || height == 0) {
            left = top = 0;
            width = height = 1;
            dummyMask = true;
        }
    } else {
        left = lay.left;
        top = lay.top;
        width = lay.width;
        height = lay.height;
        opacity = lay.opacity;
        fill_opacity = lay.fill_opacity;
        type = convBlendMode(lay.blendMode);
    }
    if(width <= 0 || height <= 0) {
        // サイズ０のレイヤはロードできない
        return;
    }

    ncbPropAccessor obj(layer);
    obj.SetValue(TJS_N("left"), left);
    obj.SetValue(TJS_N("top"), top);
    obj.SetValue(TJS_N("opacity"), opacity);
    obj.SetValue(TJS_N("fill_opacity"), fill_opacity);
    obj.SetValue(TJS_N("width"), width);
    obj.SetValue(TJS_N("height"), height);
    obj.SetValue(TJS_N("type"), type);
    obj.SetValue(TJS_N("visible"), lay.isVisible());
    obj.SetValue(TJS_N("imageLeft"), 0);
    obj.SetValue(TJS_N("imageTop"), 0);
    obj.SetValue(TJS_N("imageWidth"), width);
    obj.SetValue(TJS_N("imageHeight"), height);
    obj.SetValue(TJS_N("name"), layname(lay));

    if(imageMode == psd::IMAGE_MODE_MASK)
        obj.SetValue(TJS_N("defaultMaskColor"), mask.defaultColor);

    // 画像データのコピー
    unsigned char *buffer = (unsigned char *)obj.GetValue(
        TJS_N("mainImageBufferForWrite"), ncbTypedefs::Tag<tjs_intptr_t>());
    int pitch = obj.GetValue(TJS_N("mainImageBufferPitch"),
                             ncbTypedefs::Tag<tjs_int>());
    if(dummyMask) {
        buffer[0] = buffer[1] = buffer[2] = mask.defaultColor;
        buffer[3] = 255;
    } else {
        getLayerImage(lay, buffer, psd::BGRA_LE, pitch, imageMode);
    }
}

/**
 * レイヤデータの読み出し
 * @param layer 読み出し先レイヤ
 * @param no レイヤ番号
 */
void PSD::getLayerData(tTJSVariant layer, int no) {
    _getLayerData(layer, no, psd::IMAGE_MODE_MASKEDIMAGE);
}

/**
 * レイヤデータの読み出し(生イメージ)
 * @param layer 読み出し先レイヤ
 * @param no レイヤ番号
 */
void PSD::getLayerDataRaw(tTJSVariant layer, int no) {
    _getLayerData(layer, no, psd::IMAGE_MODE_IMAGE);
}

/**
 * レイヤデータの読み出し(マスクのみ)
 * @param layer 読み出し先レイヤ
 * @param no レイヤ番号
 */
void PSD::getLayerDataMask(tTJSVariant layer, int no) {
    _getLayerData(layer, no, psd::IMAGE_MODE_MASK);
}

/**
 * スライスデータの読み出し
 * @return スライス情報辞書 %[ top, left, bottom, right, slices:[ %[
 * id, group_id, left, top, bottom, right ], ... ] ]
 * スライス情報がない場合は void を返す
 */
tTJSVariant PSD::getSlices() {
    if(!isLoaded)
        TVPThrowExceptionMessage(TJS_N("no data"));
    tTJSVariant result;
    ncbDictionaryAccessor dict;
    ncbArrayAccessor arr;
    if(slice.isEnabled) {
        if(dict.IsValid()) {
            psd::SliceResource &sr = slice;
            dict.SetValue(TJS_N("top"), sr.boundingTop);
            dict.SetValue(TJS_N("left"), sr.boundingLeft);
            dict.SetValue(TJS_N("bottom"), sr.boundingBottom);
            dict.SetValue(TJS_N("right"), sr.boundingRight);
            dict.SetValue(TJS_N("name"), ttstr(wideToUtf8(sr.groupName)));
            if(arr.IsValid()) {
                for(int i = 0; i < (int)sr.slices.size(); i++) {
                    ncbDictionaryAccessor tmp;
                    if(tmp.IsValid()) {
                        psd::SliceItem &item = sr.slices[i];
                        tmp.SetValue(TJS_N("id"), item.id);
                        tmp.SetValue(TJS_N("group_id"), item.groupId);
                        tmp.SetValue(TJS_N("origin"), item.origin);
                        tmp.SetValue(TJS_N("type"), item.type);
                        tmp.SetValue(TJS_N("left"), item.left);
                        tmp.SetValue(TJS_N("top"), item.top);
                        tmp.SetValue(TJS_N("right"), item.right);
                        tmp.SetValue(TJS_N("bottom"), item.bottom);
                        tmp.SetValue(TJS_N("color"),
                                     ((item.colorA << 24) |
                                      (item.colorR << 16) | (item.colorG << 8) |
                                      item.colorB));
                        tmp.SetValue(TJS_N("cell_text_is_html"),
                                     item.isCellTextHtml);
                        tmp.SetValue(TJS_N("horizontal_alignment"),
                                     item.horizontalAlign);
                        tmp.SetValue(TJS_N("vertical_alignment"),
                                     item.verticalAlign);
                        tmp.SetValue(TJS_N("associated_layer_id"),
                                     item.associatedLayerId);
                        tmp.SetValue(TJS_N("name"),
                                     ttstr(wideToUtf8(item.name)));
                        tmp.SetValue(TJS_N("url"), ttstr(wideToUtf8(item.url)));
                        tmp.SetValue(TJS_N("target"),
                                     ttstr(wideToUtf8(item.target)));
                        tmp.SetValue(TJS_N("message"),
                                     ttstr(wideToUtf8(item.message)));
                        tmp.SetValue(TJS_N("alt_tag"),
                                     ttstr(wideToUtf8(item.altTag)));
                        tmp.SetValue(TJS_N("cell_text"),
                                     ttstr(wideToUtf8(item.cellText)));
                        arr.SetValue((tjs_int32)i, tmp.GetDispatch());
                    }
                }
                dict.SetValue(TJS_N("slices"), arr.GetDispatch());
            }
            result = dict;
        }
    }
    return result;
}

/**
 * ガイドデータの読み出し
 * @return ガイド情報辞書 %[ vertical:[ x1, x2, ... ], horizontal:[
 * y1, y2, ... ] ] ガイド情報がない場合は void を返す
 */
tTJSVariant PSD::getGuides() {
    if(!isLoaded)
        TVPThrowExceptionMessage(TJS_N("no data"));
    tTJSVariant result;
    ncbDictionaryAccessor dict;
    ncbArrayAccessor vert, horz;
    if(gridGuide.isEnabled) {
        psd::GridGuideResource gg = gridGuide;
        if(dict.IsValid() && vert.IsValid() && horz.IsValid()) {
            dict.SetValue(TJS_N("horz_grid"), gg.horizontalGrid);
            dict.SetValue(TJS_N("vert_grid"), gg.verticalGrid);
            dict.SetValue(TJS_N("vertical"), vert.GetDispatch());
            dict.SetValue(TJS_N("horizontal"), horz.GetDispatch());
            for(int i = 0, v = 0, h = 0; i < (int)gg.guides.size(); i++) {
                if(gg.guides[i].direction == 0) {
                    vert.SetValue(v++, gg.guides[i].location);
                } else {
                    horz.SetValue(h++, gg.guides[i].location);
                }
            }
            result = dict;
        }
    }
    return result;
}

/**
 * 合成結果の取得。取得領域は画像全体サイズ内におさまってる必要があります
 * 注意：PSDファイル自体に合成済み画像が存在しない場合は取得に失敗します
 *
 * @param layer 格納先レイヤ(width,heightサイズに調整される)
 * @return 取得に成功したら true
 */
bool PSD::getBlend(tTJSVariant layer) {
    if(layer.Type() != tvtObject ||
       layer.AsObjectNoAddRef()->IsInstanceOf(0, 0, 0, TJS_N("Layer"),
                                               nullptr) != TJS_S_TRUE) {
        TVPThrowExceptionMessage(TJS_N("not layer"));
    }

    // 合成結果を生成
    if(imageData) {

        // 格納先を調整
        ncbPropAccessor obj(layer);
        obj.SetValue(TJS_N("width"), get_width());
        obj.SetValue(TJS_N("height"), get_height());
        obj.SetValue(TJS_N("imageLeft"), 0);
        obj.SetValue(TJS_N("imageTop"), 0);
        obj.SetValue(TJS_N("imageWidth"), get_width());
        obj.SetValue(TJS_N("imageHeight"), get_height());

        // 画像データのコピー
        unsigned char *buffer = (unsigned char *)obj.GetValue(
            TJS_N("mainImageBufferForWrite"), ncbTypedefs::Tag<tjs_intptr_t>());
        int pitch = obj.GetValue(TJS_N("mainImageBufferPitch"),
                                 ncbTypedefs::Tag<tjs_int>());
        getMergedImage(buffer, psd::BGRA_LE, pitch);

        return true;
    }

    return false;
}

/**
 * レイヤーカンプ
 */
tTJSVariant PSD::getLayerComp() {
    if(!isLoaded)
        TVPThrowExceptionMessage(TJS_N("no data"));
    tTJSVariant result;
    ncbDictionaryAccessor dict;
    ncbArrayAccessor arr;
    int compNum = layerComps.size();
    if(compNum > 0) {
        if(dict.IsValid()) {
            dict.SetValue(TJS_N("last_applied_id"), lastAppliedCompId);
            if(arr.IsValid()) {
                for(int i = 0; i < compNum; i++) {
                    ncbDictionaryAccessor tmp;
                    if(tmp.IsValid()) {
                        psd::LayerComp &comp = layerComps[i];
                        tmp.SetValue(TJS_N("id"), comp.id);
                        tmp.SetValue(TJS_N("record_visibility"),
                                     comp.isRecordVisibility);
                        tmp.SetValue(TJS_N("record_position"),
                                     comp.isRecordPosition);
                        tmp.SetValue(TJS_N("record_appearance"),
                                     comp.isRecordAppearance);
                        tmp.SetValue(TJS_N("name"), ttstr(wideToUtf8(comp.name)));
                        tmp.SetValue(TJS_N("comment"),
                                     ttstr(wideToUtf8(comp.comment)));
                        arr.SetValue((tjs_int32)i, tmp.GetDispatch());
                    }
                }
                dict.SetValue(TJS_N("comps"), arr.GetDispatch());
            }
            result = dict;
        }
    }
    return result;
}

// レイヤ名を返す
ttstr PSD::path_layname(psd::LayerInfo &lay) {
    ttstr ret = layname(lay);
    // 正規化
    ttstr from = "/";
    ttstr to = "_";
    ret.Replace(from, to, true);
    ret.ToLowerCase();
    return ret;
}

// レイヤのパス名を返す
ttstr PSD::pathname(psd::LayerInfo &lay) {
    ttstr name = "";
    psd::LayerInfo *p = lay.parent;
    while(p) {
        name = path_layname(*p) + "/" + name;
        p = p->parent;
    }
    return ttstr("root/") + name;
}

// ストレージ処理用データの初期化
void PSD::startStorage() {
    if(!storageStarted) {
        storageStarted = true;
        // レイヤ検索用の情報を生成
        int count = (int)layerList.size();
        for(int i = count - 1; i >= 0; i--) {
            psd::LayerInfo &lay = layerList[i];
            if(lay.layerType == psd::LAYER_TYPE_NORMAL) {
                pathMap[pathname(lay)][path_layname(lay)] = i;
                layerIdIdxMap[lay.layerId] = i;
            }
        }
    }
}

bool checkAllNum(const tjs_char *p) {
    while(*p != '\0') {
        if(!(*p >= '0' && *p <= '9')) {
            return false;
        }
        p++;
    }
    return true;
}

/*
 * 指定した名前のレイヤの存在チェック
 * @param name パスを含むレイヤ名
 * @param layerIdxRet レイヤインデックス番号を返す
 */
bool PSD::CheckExistentStorage(const ttstr &filename, int *layerIdxRet) {
    startStorage();

    // ルート部を取得
    const tjs_char *p = filename.c_str();

    // id指定の場合
    if(TJS_strncmp(p, TJS_N("id/"), 3) == 0) {

        p += 3;

        // 拡張子を除去して判定
        const tjs_char *q;
        if(!(q = TJS_strchr(p, '/')) &&
           ((q = TJS_strchr(p, '.')) && (TJS_strcmp(q, BMPEXT) == 0))) {
            ttstr name = ttstr(p, q - p);
            q = name.c_str();
            if(checkAllNum(q)) { // 文字混入禁止
                int id = TJS_atoi(q);
                auto n = layerIdIdxMap.find(id);
                if(n != layerIdIdxMap.end()) {
                    if(layerIdxRet)
                        *layerIdxRet = n->second;
                    return true;
                }
            }
        }

    } else {

        // パスを分離
        ttstr pname, fname;
        // 最後の/を探す
        const tjs_char *q;
        if((q = TJS_strchr(p, '/'))) {
            pname = ttstr(p, q - p + 1);
            fname = ttstr(q + 1);
        } else {
            return false;
        }

        // 拡張子分離
        ttstr basename;
        p = fname.c_str();
        // 最初の . を探す
        if((q = TJS_strchr(p, '.')) && (TJS_strcmp(q, BMPEXT) == 0)) {
            basename = ttstr(p, q - p);
        } else {
            return false;
        }

        // 名前を探す
        auto n = pathMap.find(pname);
        if(n != pathMap.end()) {
            const NameIdxMap &names = n->second;
            auto m = names.find(basename);
            if(m != names.end()) {
                if(layerIdxRet)
                    *layerIdxRet = m->second;
                return true;
            }
        }
    }

    return false;
}

/*
 * 指定したパスにあるファイル名一覧の取得
 * @param pathname パス名
 * @param lister リスト取得用インターフェース
 */
void PSD::GetListAt(const ttstr &pathname, iTVPStorageLister *lister) {
    startStorage();

    // ID一覧から名前を生成
    if(pathname == "id/") {
        auto it = layerIdIdxMap.begin();
        while(it != layerIdIdxMap.end()) {
            ttstr name = ttstr(it->first);
            lister->Add(name + BMPEXT);
            it++;
        }
        return;
    }

    // パス登録情報から名前を生成
    auto n = pathMap.find(pathname);
    if(n != pathMap.end()) {
        const NameIdxMap &names = n->second;
        auto it = names.begin();
        while(it != names.end()) {
            ttstr name = it->first;
            lister->Add(name + BMPEXT);
            it++;
        }
    }
}

/*
 * 指定した名前のレイヤの画像ファイルをストリームで返す
 * @param name パスを含むレイヤ名
 * @return ファイルストリーム
 */
tTJSBinaryStream *PSD::openLayerImage(const ttstr &name) {
    int layerIdx;
    if(CheckExistentStorage(name, &layerIdx)) {
        if(layerIdx < (int)layerList.size()) {
            psd::LayerInfo &lay = layerList[layerIdx];

            if(lay.layerType != psd::LAYER_TYPE_NORMAL || lay.width <= 0 ||
               lay.height <= 0) {
                return nullptr;
            }
            int width = lay.width;
            int height = lay.height;
            int pitch = width * 4;

            int hsize = sizeof(TVP_WIN_BITMAPFILEHEADER);
            int isize = hsize + sizeof(TVP_WIN_BITMAPINFOHEADER);
            int size = isize + pitch * height;

            // メモリ上にBMP画像を作成してストリームとして返す
            auto *binary_stream = new tTVPMemoryStream();
            binary_stream->SetSize(static_cast<tjs_uint>(size));
            auto *handle = static_cast<uint8_t *>(
                binary_stream->GetInternalBuffer());
            if(handle != nullptr) {

                TVP_WIN_BITMAPFILEHEADER bfh{};
                bfh.bfType = 'B' + ('M' << 8);
                bfh.bfSize = size;
                bfh.bfReserved1 = 0;
                bfh.bfReserved2 = 0;
                bfh.bfOffBits = isize;
                memcpy(handle, &bfh, sizeof bfh);

                TVP_WIN_BITMAPINFOHEADER bih{};
                bih.biSize = sizeof(bih);
                bih.biWidth = width;
                bih.biHeight = height;
                bih.biPlanes = 1;
                bih.biBitCount = 32;
                bih.biCompression = BI_RGB;
                bih.biSizeImage = 0;
                bih.biXPelsPerMeter = 0;
                bih.biYPelsPerMeter = 0;
                bih.biClrUsed = 0;
                bih.biClrImportant = 0;
                memcpy(handle + hsize, &bih, sizeof bih);
                getLayerImage(lay, handle + isize + pitch * (height - 1),
                              psd::BGRA_LE, -pitch,
                              psd::IMAGE_MODE_MASKEDIMAGE);
                binary_stream->Seek(0, TJS_BS_SEEK_SET);
                return binary_stream;
            }
            delete binary_stream;
        }
    }
    return nullptr;
}

NCB_REGISTER_CLASS(PSD) {

    Factory(&ClassT::factory);

    Variant(TJS_N("color_mode_bitmap"), (tjs_int64)psd::COLOR_MODE_BITMAP);
    Variant(TJS_N("color_mode_grayscale"),
            (tjs_int64)psd::COLOR_MODE_GRAYSCALE);
    Variant(TJS_N("color_mode_indexed"), (tjs_int64)psd::COLOR_MODE_INDEXED);
    Variant(TJS_N("color_mode_rgb"), (tjs_int64)psd::COLOR_MODE_RGB);
    Variant(TJS_N("color_mode_cmyk"), (tjs_int64)psd::COLOR_MODE_CMYK);
    Variant(TJS_N("color_mode_multichannel"),
            (tjs_int64)psd::COLOR_MODE_MULTICHANNEL);
    Variant(TJS_N("color_mode_duotone"), (tjs_int64)psd::COLOR_MODE_DUOTONE);
    Variant(TJS_N("color_mode_lab"), (tjs_int64)psd::COLOR_MODE_LAB);

    Variant(TJS_N("blend_mode_normal"), (tjs_int64)psd::BLEND_MODE_NORMAL);
    Variant(TJS_N("blend_mode_dissolve"), (tjs_int64)psd::BLEND_MODE_DISSOLVE);
    Variant(TJS_N("blend_mode_darken"), (tjs_int64)psd::BLEND_MODE_DARKEN);
    Variant(TJS_N("blend_mode_multiply"), (tjs_int64)psd::BLEND_MODE_MULTIPLY);
    Variant(TJS_N("blend_mode_color_burn"),
            (tjs_int64)psd::BLEND_MODE_COLOR_BURN);
    Variant(TJS_N("blend_mode_linear_burn"),
            (tjs_int64)psd::BLEND_MODE_LINEAR_BURN);
    Variant(TJS_N("blend_mode_lighten"), (tjs_int64)psd::BLEND_MODE_LIGHTEN);
    Variant(TJS_N("blend_mode_screen"), (tjs_int64)psd::BLEND_MODE_SCREEN);
    Variant(TJS_N("blend_mode_color_dodge"),
            (tjs_int64)psd::BLEND_MODE_COLOR_DODGE);
    Variant(TJS_N("blend_mode_linear_dodge"),
            (tjs_int64)psd::BLEND_MODE_LINEAR_DODGE);
    Variant(TJS_N("blend_mode_overlay"), (tjs_int64)psd::BLEND_MODE_OVERLAY);
    Variant(TJS_N("blend_mode_soft_light"),
            (tjs_int64)psd::BLEND_MODE_SOFT_LIGHT);
    Variant(TJS_N("blend_mode_hard_light"),
            (tjs_int64)psd::BLEND_MODE_HARD_LIGHT);
    Variant(TJS_N("blend_mode_vivid_light"),
            (tjs_int64)psd::BLEND_MODE_VIVID_LIGHT);
    Variant(TJS_N("blend_mode_linear_light"),
            (tjs_int64)psd::BLEND_MODE_LINEAR_LIGHT);
    Variant(TJS_N("blend_mode_pin_light"),
            (tjs_int64)psd::BLEND_MODE_PIN_LIGHT);
    Variant(TJS_N("blend_mode_hard_mix"), (tjs_int64)psd::BLEND_MODE_HARD_MIX);
    Variant(TJS_N("blend_mode_difference"),
            (tjs_int64)psd::BLEND_MODE_DIFFERENCE);
    Variant(TJS_N("blend_mode_exclusion"),
            (tjs_int64)psd::BLEND_MODE_EXCLUSION);
    Variant(TJS_N("blend_mode_hue"), (tjs_int64)psd::BLEND_MODE_HUE);
    Variant(TJS_N("blend_mode_saturation"),
            (tjs_int64)psd::BLEND_MODE_SATURATION);
    Variant(TJS_N("blend_mode_color"), (tjs_int64)psd::BLEND_MODE_COLOR);
    Variant(TJS_N("blend_mode_luminosity"),
            (tjs_int64)psd::BLEND_MODE_LUMINOSITY);
    Variant(TJS_N("blend_mode_pass_through"),
            (tjs_int64)psd::BLEND_MODE_PASS_THROUGH);

    // NOTE libpsd 非互換モード
    Variant(TJS_N("blend_mode_darker_color"),
            (tjs_int64)psd::BLEND_MODE_DARKER_COLOR);
    Variant(TJS_N("blend_mode_lighter_color"),
            (tjs_int64)psd::BLEND_MODE_LIGHTER_COLOR);
    Variant(TJS_N("blend_mode_subtract"), (tjs_int64)psd::BLEND_MODE_SUBTRACT);
    Variant(TJS_N("blend_mode_divide"), (tjs_int64)psd::BLEND_MODE_DIVIDE);

    // NOTE この定数はlibpsd互換ではありません(folderまでは互換)
    Variant(TJS_N("layer_type_normal"), (tjs_int64)psd::LAYER_TYPE_NORMAL);
    Variant(TJS_N("layer_type_hidden"), (tjs_int64)psd::LAYER_TYPE_HIDDEN);
    Variant(TJS_N("layer_type_folder"), (tjs_int64)psd::LAYER_TYPE_FOLDER);
    Variant(TJS_N("layer_type_adjust"), (tjs_int64)psd::LAYER_TYPE_ADJUST);
    Variant(TJS_N("layer_type_fill"), (tjs_int64)psd::LAYER_TYPE_FILL);

    NCB_METHOD(load);

#define INTPROP(name) Property(TJS_N(#name), &Class::get_##name, 0)

    INTPROP(width);
    INTPROP(height);
    INTPROP(channels);
    INTPROP(depth);
    INTPROP(color_mode);
    INTPROP(layer_count);

    NCB_METHOD(getLayerType);
    NCB_METHOD(getLayerName);
    NCB_METHOD(getLayerInfo);
    NCB_METHOD(getLayerData);
    NCB_METHOD(getLayerDataRaw);
    NCB_METHOD(getLayerDataMask);

    NCB_METHOD(getSlices);
    NCB_METHOD(getGuides);
    NCB_METHOD(getBlend);
    NCB_METHOD(getLayerComp);

    NCB_METHOD(clearStorageCache);
}