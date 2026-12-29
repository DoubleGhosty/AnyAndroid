#pragma once
// android.media natives.
#include <cstdint>
#include <memory>
#include <vector>

#include "dex-engine/native_registry.h"
#include "dex-engine/runtime.h"
#include "framework-bridge/media_extractor.h"
#include "framework-bridge/media_muxer.h"

namespace aa::bridge {

// The bytes of a descriptor of the device's file system from `offset`, at most `length`; it is closed
// with the source, which can be read from any thread. VfsError when it is not a file.
std::shared_ptr<media::ByteSource> file_source(int32_t own_fd, int64_t offset, int64_t length);

// JMediaDataSource: a copy of what an application's android.media.MediaDataSource gives through getSize and
// readAt, at most 256 MiB (an exception ends it there), and its close, whose exceptions are only logged.
std::shared_ptr<media::ByteSource> data_source_copy(rt::Runtime& rt, rt::Handle source);
void close_data_source(rt::Runtime& rt, rt::Handle source);

// The bytes of a ByteBuffer from its position to its limit (a csd-N value of a MediaFormat).
std::vector<uint8_t> byte_buffer_bytes(rt::Runtime& rt, rt::Handle buffer);

// A format as the Java classes take it: a HashMap of Integer, Long, String, and ByteBuffer.wrap of a copy.
rt::Handle format_map(rt::Runtime& rt, const media::Format& format);

// MediaPlayer with its player in this process (framework_media_player.cpp): WAV, Ogg Vorbis, MP3, AAC,
// and MP4 with its pictures.
void register_framework_media_player(rt::NativeRegistry& r);

// MediaCodec and MediaCodecList on the decoders of media_codec_mf.h (framework_media_codec.cpp).
void register_framework_media_codec(rt::NativeRegistry& r);

// MediaExtractor on the MP4, ADTS and MP3 extractors of media_extractor.h (framework_media_extractor.cpp).
void register_framework_media_extractor(rt::NativeRegistry& r);

// MediaMetadataRetriever on media_retriever.h (framework_media_retriever.cpp).
void register_framework_media_retriever(rt::NativeRegistry& r);

// MediaMuxer on media_muxer.h (framework_media_muxer.cpp).
void register_framework_media_muxer(rt::NativeRegistry& r);
// Where a writer's file goes: a descriptor of its own on the device's file system, closed with it; used from any thread.
std::unique_ptr<media::MuxerSink> file_sink(int32_t own_fd);

// MediaRecorder on media_recorder.h (framework_media_recorder.cpp).
void register_framework_media_recorder(rt::NativeRegistry& r);

// ImageReader on image_queue.h (framework_image_reader.cpp).
void register_framework_image_reader(rt::NativeRegistry& r);
// ImageWriter, and SurfaceUtils of camera2 (framework_image_writer.cpp).
void register_framework_image_writer(rt::NativeRegistry& r);

// AudioTrack on the output of audio_flinger.h (framework_audio_track.cpp).
void register_framework_audio_record(rt::NativeRegistry& r);
void register_framework_audio_input(rt::NativeRegistry& r);
void register_framework_audio_track(rt::NativeRegistry& r);

// SoundPool on media_decoder.h and audio_flinger.h (framework_sound_pool.cpp).
void register_framework_sound_pool(rt::NativeRegistry& r);

// ToneGenerator on tone_generator.h (framework_tone_generator.cpp).
void register_framework_tone_generator(rt::NativeRegistry& r);

}  // namespace aa::bridge
