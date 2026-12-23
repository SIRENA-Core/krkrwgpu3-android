#include "tjsCommHead.h"

#include "Platform.h"
#include "PlatformFile.h"
#include "android_host_ui.h"
#include "common/EngineSession.h"
#include "common/PlatformServices.h"

#include <android/asset_manager.h>
#include <sys/system_properties.h>

#include <cstdlib>
#include <string>

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_krkrwgpu3_KRKRActivity_setNativeAssetManager(JNIEnv* env,
                                                        jobject instance,
                                                        jobject assetManager)
{
    if (!krkrwgpu3::androidhost::AttachHost(env, instance, assetManager))
        krkrwgpu3::native::LogError("setNativeAssetManager: host UI attach failed");
}

tTVPMemoryStream* GetResourceStream(const ttstr& filename)
{
    AAssetManager* manager = krkrwgpu3::androidhost::AssetManager();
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
        const int read = AAsset_read(assetFile, ret->GetInternalBuffer(), fileLength);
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

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_krkrwgpu3_KRKRActivity_nativeRequestStop(JNIEnv*, jclass)
{
    krkrwgpu3::RequestSessionStop();
}

extern "C" JNIEXPORT void JNICALL
Java_org_tvp_krkrwgpu3_KRKRActivity_nativeReleaseHost(JNIEnv* env, jobject instance)
{
    krkrwgpu3::androidhost::ReleaseHost(env, instance);
}
