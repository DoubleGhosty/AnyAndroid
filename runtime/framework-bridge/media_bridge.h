#pragma once
// android.media natives (framework_media_player.cpp).
#include "dex-engine/native_registry.h"

namespace aa::bridge {

// MediaPlayer without a media server: built and released as on Android, no source accepted.
void register_framework_media_player(rt::NativeRegistry& r);

}  // namespace aa::bridge
