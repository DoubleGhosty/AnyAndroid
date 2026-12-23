#pragma once
// android.media natives (framework_media_player.cpp).
#include "dex-engine/native_registry.h"

namespace aa::bridge {

// MediaPlayer with its player in this process (framework_media_player.cpp): WAV, Ogg Vorbis, MP3, AAC.
void register_framework_media_player(rt::NativeRegistry& r);

// MediaCodec and MediaCodecList on the decoders of media_codec_mf.h (framework_media_codec.cpp).
void register_framework_media_codec(rt::NativeRegistry& r);

// MediaExtractor on the MP4 and ADTS extractors of media_extractor.h (framework_media_extractor.cpp).
void register_framework_media_extractor(rt::NativeRegistry& r);

// AudioTrack on the output of audio_flinger.h (framework_audio_track.cpp).
void register_framework_audio_track(rt::NativeRegistry& r);

// SoundPool on media_decoder.h and audio_flinger.h (framework_sound_pool.cpp).
void register_framework_sound_pool(rt::NativeRegistry& r);

}  // namespace aa::bridge
