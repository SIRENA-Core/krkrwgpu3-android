#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformFile.h"
#include "native_internal.h"

#include <android/asset_manager.h>
#include <atomic>
#include <cstdlib>
#include <string>
#include <sys/system_properties.h>

namespace
{
std::atomic<AAssetManager*> assetManager{nullptr};
}

namespace krhost
{
void SetAssetManager(AAssetManager* manager)
{
    assetManager.store(manager, std::memory_order_release);
}

AAssetManager* GetAssetManager()
{
    return assetManager.load(std::memory_order_acquire);
}
} // namespace krhost

tTVPMemoryStream* GetResourceStream(const ttstr& filename)
{
    AAssetManager* manager = krhost::GetAssetManager();
    if (!manager)
        return nullptr;
    const std::string name = filename.AsStdString();
    AAsset* assetFile = AAssetManager_open(manager, name.c_str(), AASSET_MODE_BUFFER);
    if (!assetFile)
        return nullptr;
    const size_t fileLength = static_cast<size_t>(AAsset_getLength(assetFile));
    tTVPMemoryStream* ret = new tTVPMemoryStream(nullptr, fileLength);
    if (fileLength > 0)
    {
        const int read =
            AAsset_read(assetFile, ret->GetInternalBuffer(), static_cast<size_t>(fileLength));
        if (read < 0)
            ret->SetSize(0);
    }
    AAsset_close(assetFile);
    return ret;
}

std::string TVPGetPackageVersionString()
{
    return "android";
}

ttstr TVPGetOSName()
{
    // Android版本检测
    char sdk_ver[PROP_VALUE_MAX];
    char release[PROP_VALUE_MAX];

    __system_property_get("ro.build.version.sdk", sdk_ver);
    __system_property_get("ro.build.version.release", release);

    std::string version = release;

    // 添加Android版本名称
    const int sdk = atoi(sdk_ver);
    switch (sdk)
    {
        case 34:
            version += " (14)";
            break;
        case 33:
            version += " (13)";
            break;
        case 32:
            version += " (12L)";
            break;
        case 31:
            version += " (12)";
            break;
        case 30:
            version += " (11)";
            break;
        case 29:
            version += " (10)";
            break;
        case 28:
            version += " (9 Pie)";
            break;
        case 27:
            version += " (8.1 Oreo)";
            break;
        case 26:
            version += " (8.0 Oreo)";
            break;
        case 25:
            version += " (7.1 Nougat)";
            break;
        case 24:
            version += " (7.0 Nougat)";
            break;
        case 23:
            version += " (6.0 Marshmallow)";
            break;
        case 22:
            version += " (5.1 Lollipop)";
            break;
        case 21:
            version += " (5.0 Lollipop)";
            break;
        default:
            break;
    }

    return "Android " + version;
}
