#pragma once
// android.media natives (framework_media_player.cpp).
#include "dex-engine/native_registry.h"

namespace aa::bridge {

// MediaPlayer without a media server: built and released as on Android, no source accepted.
void register_framework_media_player(rt::NativeRegistry& r);

// AudioTrack on the output of audio_flinger.h (framework_audio_track.cpp).
void register_framework_audio_track(rt::NativeRegistry& r);

}  // namespace aa::bridge
