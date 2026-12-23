#pragma once

#include <android/asset_manager.h>
#include <jni.h>

namespace krkrwgpu3
{
namespace androidhost
{
// Captures the JavaVM, Activity global reference, HostUiBridge class/method IDs
// and AssetManager from the UI thread (called by setNativeAssetManager during
// Activity.onCreate). Any previously attached Activity is released and its
// generation invalidated.
bool AttachHost(JNIEnv* env, jobject activity, jobject assetManager);

// Releases the attached host generation, clears pending requests and deletes
// the global references. When activity is non-null only releases if it is
// still the currently attached Activity, so a stale Activity's onDestroy cannot
// tear down a newer host. Idempotent.
void ReleaseHost(JNIEnv* env, jobject activity);
void ReleaseHost();

// AssetManager captured by the last AttachHost, or nullptr when detached.
AAssetManager* AssetManager();
} // namespace androidhost
} // namespace krkrwgpu3
