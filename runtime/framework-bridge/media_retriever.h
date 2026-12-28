#pragma once
// What a sound or video file says of itself and shows of itself: StagefrightMetadataRetriever.cpp and
// FrameDecoder.cpp (VideoFrameDecoder) of android-17.0.0_r1 over the extractors of media_extractor.h and the
// decoders of media_codec_mf.h, for android.media.MediaMetadataRetriever (framework_media_retriever.cpp).
//
// - The metadata: the file's tags (their encoding found out: media_tag_encoding.h), its tracks, its length.
// - The pictures: the first video track decoded from the sync sample a time leads to; one alone for the three
//   options that go to a sync sample, as far as the wanted one for OPTION_CLOSEST and a frame's number.
//
// Not done: the images of a HEIF or AVIF file (no extractor takes one), 10-bit pictures and HDR, and what no
// decoder here takes (H.264 is the only video codec: media_codec_mf.h).
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "framework-bridge/media_codec_mf.h"
#include "framework-bridge/media_extractor.h"

namespace aa::bridge::media {

// A VideoFrame: the picture as decoded, and how it is to be shown.
struct VideoFrame {
  int32_t width = 0, height = 0;
  int32_t display_width = 0, display_height = 0;  // before the rotation
  int32_t rotation = 0;                           // clockwise degrees
  std::vector<uint32_t> pixels;                   // opaque RGBA bytes
};
// The same, turned (the JNI's rotate): width and height change places for 90 and 270 degrees. Another angle
// leaves it blank, as there.
VideoFrame turned(VideoFrame frame);

class Retriever {
 public:
  // Null with the reason (French) when no extractor takes the source.
  static std::unique_ptr<Retriever> open(std::shared_ptr<ByteSource> source, std::string* error);

  // By MediaMetadataRetriever.METADATA_KEY_*; null when the file does not say.
  const std::string* metadata(int32_t key);
  // The cover; null without one.
  const std::vector<uint8_t>* album_art() const;

  // `option`: MediaMetadataRetriever.OPTION_*. A negative time: the picture that best stands for the video.
  bool frame_at_time(int64_t time_us, int32_t option, VideoFrame& out, std::string* error);
  // The picture of that number, in the order they are shown; the ones that follow the last one asked for
  // come from the same decoder.
  bool frame_at_index(int32_t index, VideoFrame& out, std::string* error);

 private:
  Retriever(std::shared_ptr<ByteSource> source, Container container);
  void parse();
  bool start(int64_t target, int32_t option, std::string* error);
  bool feed(std::string* error);
  bool next_picture(VideoFrame& out, std::string* error);

  std::shared_ptr<ByteSource> source_;
  Extractor extractor_;
  std::optional<std::map<int32_t, std::string>> metadata_;  // once asked for

  size_t track_ = 0;  // the video track being decoded
  std::unique_ptr<Decoder> decoder_;
  std::deque<DecodedBuffer> decoded_;
  OutputFormat format_;
  int64_t wanted_us_ = -1;     // no picture before that one counts
  bool to_the_picture_ = false;  // decode up to it, not the sync sample alone
  bool fed_ = false;           // the decoder has the end of the stream
  int64_t last_index_ = -1;    // of the last picture frame_at_index gave, when its decoder can go on
};

}  // namespace aa::bridge::media
