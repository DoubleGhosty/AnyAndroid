#include "framework-bridge/media_retriever.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#include "framework-bridge/media_tag_encoding.h"
#include "framework-bridge/video_output.h"

namespace aa::bridge::media {

namespace {

// MediaMetadataRetriever.METADATA_KEY_*.
enum Key : int32_t {
  kCdTrackNumber = 0,
  kAlbum = 1,
  kArtist = 2,
  kAuthor = 3,
  kComposer = 4,
  kDate = 5,
  kGenre = 6,
  kTitle = 7,
  kYear = 8,
  kDuration = 9,
  kNumTracks = 10,
  kWriter = 11,
  kMimeType = 12,
  kAlbumArtist = 13,
  kDiscNumber = 14,
  kCompilation = 15,
  kHasAudio = 16,
  kHasVideo = 17,
  kVideoWidth = 18,
  kVideoHeight = 19,
  kBitrate = 20,
  kTimedTextLanguages = 21,
  kLocation = 23,
  kVideoRotation = 24,
  kCaptureFrameRate = 25,
  kVideoFrameCount = 32,
  kColorStandard = 35,
  kColorTransfer = 36,
  kColorRange = 37,
  kSampleRate = 38,
  kBitsPerSample = 39,
  kVideoCodecMimeType = 40,
};

// MediaSource::ReadOptions::SeekMode, which the options are.
constexpr int32_t kSeekClosest = 3, kSeekFrameIndex = 4;

std::optional<int32_t> int_of(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  if (!v || v->type != FormatValue::Type::kInt32) return std::nullopt;
  return int32_t(v->number);
}

std::vector<uint8_t> bytes_of(const Format& f, const char* key) {
  const FormatValue* v = f.find(key);
  return v ? v->bytes : std::vector<uint8_t>();
}

bool starts_with(const std::string& mime, std::string_view kind) { return mime.compare(0, kind.size(), kind) == 0; }

// Whether an access unit holds an IDR picture (avc_utils' IsIDR).
bool has_idr(std::span<const uint8_t> unit) {
  for (size_t i = 0; i + 3 < unit.size(); ++i) {
    if (unit[i] == 0 && unit[i + 1] == 0 && unit[i + 2] == 1 && (unit[i + 3] & 0x1f) == 5) return true;
  }
  return false;
}

}  // namespace

VideoFrame turned(VideoFrame in) {
  if (in.rotation == 0) return in;
  VideoFrame out;
  const bool sideways = in.rotation == 90 || in.rotation == 270;
  const size_t w = size_t(in.width), h = size_t(in.height);
  out.width = sideways ? in.height : in.width;
  out.height = sideways ? in.width : in.height;
  out.display_width = sideways ? in.display_height : in.display_width;
  out.display_height = sideways ? in.display_width : in.display_height;
  out.pixels.resize(w * h);
  for (size_t y = 0; y < h; ++y) {
    for (size_t x = 0; x < w; ++x) {
      const uint32_t pixel = in.pixels[y * w + x];
      if (in.rotation == 90) out.pixels[x * h + h - 1 - y] = pixel;
      else if (in.rotation == 180) out.pixels[(h - 1 - y) * w + w - 1 - x] = pixel;
      else if (in.rotation == 270) out.pixels[(w - 1 - x) * h + y] = pixel;
    }
  }
  return out;
}

std::unique_ptr<Retriever> Retriever::open(std::shared_ptr<ByteSource> source, std::string* error) {
  Container container;
  if (!open_container(*source, container, error)) return nullptr;
  return std::unique_ptr<Retriever>(new Retriever(std::move(source), std::move(container)));
}

Retriever::Retriever(std::shared_ptr<ByteSource> source, Container container)
    : source_(source), extractor_(std::move(source), std::move(container)) {}

const std::vector<uint8_t>* Retriever::album_art() const {
  const FormatValue* art = extractor_.container().metadata.find("albumart");
  return art ? &art->bytes : nullptr;
}

const std::string* Retriever::metadata(int32_t key) {
  if (!metadata_) parse();
  const auto found = metadata_->find(key);
  return found == metadata_->end() ? nullptr : &found->second;
}

// parseMetaData.
void Retriever::parse() {
  std::map<int32_t, std::string>& out = metadata_.emplace();
  const Container& file = extractor_.container();
  // `name`: the encoding of that one is found out, with all of them to go by. The keys are the extractors',
  // where kKeyWriter is "lyricist" (AMEDIAFORMAT_KEY_LYRICIST).
  static constexpr struct {
    const char* from;
    int32_t to;
    const char* name;
  } kMap[] = {
      {"cdtracknum", kCdTrackNumber, "tracknumber"}, {"discnum", kDiscNumber, "discnumber"},
      {"album", kAlbum, "album"},                    {"artist", kArtist, "artist"},
      {"albumartist", kAlbumArtist, "albumartist"},  {"author", kAuthor, nullptr},
      {"composer", kComposer, "composer"},           {"date", kDate, nullptr},
      {"genre", kGenre, "genre"},                    {"title", kTitle, "title"},
      {"year", kYear, "year"},                       {"lyricist", kWriter, "writer"},
      {"compilation", kCompilation, "compilation"},  {"location", kLocation, nullptr},
  };
  if (const FormatValue* mime = file.format.find("mime")) out[kMimeType] = mime->text;
  Tags tags;
  for (const auto& m : kMap) {
    const FormatValue* v = file.metadata.find(m.from);
    if (!v || v->type != FormatValue::Type::kString) continue;
    if (m.name) tags.emplace_back(m.name, v->text);
    else out[m.to] = v->text;
  }
  detect_and_convert(tags);
  for (const auto& [name, value] : tags) {
    for (const auto& m : kMap) {
      if (m.name && name == m.name) out[m.to] = value;
    }
  }

  out[kNumTracks] = std::to_string(file.tracks.size());
  if (const FormatValue* rate = file.metadata.find("capture-rate")) out[kCaptureFrameRate] = rate->text;

  bool has_audio = false, has_video = false;
  std::optional<int32_t> audio_bitrate;
  int64_t longest = 0;
  std::string languages;
  for (const Track& t : file.tracks) {
    if (const FormatValue* d = t.format.find("durationUs")) longest = std::max(longest, d->number);
    if (!has_audio && starts_with(t.mime, "audio/")) {
      has_audio = true;
      out[kHasAudio] = "yes";
      audio_bitrate = int_of(t.format, "bitrate");
      if (const auto bits = int_of(t.format, "bits-per-sample"); bits && *bits >= 0) out[kBitsPerSample] = std::to_string(*bits);
      if (const auto rate = int_of(t.format, "sample-rate"); rate && *rate >= 0) out[kSampleRate] = std::to_string(*rate);
    } else if (!has_video && starts_with(t.mime, "video/")) {
      const auto width = int_of(t.format, "width"), height = int_of(t.format, "height");
      if (!width || !height) continue;
      has_video = true;
      out[kHasVideo] = "yes";
      out[kVideoWidth] = std::to_string(*width);
      out[kVideoHeight] = std::to_string(*height);
      out[kVideoRotation] = std::to_string(int_of(t.format, "rotation-degrees").value_or(0));
      out[kVideoCodecMimeType] = t.mime;
      if (const auto count = int_of(t.format, "frame-count"); count && *count > 0) out[kVideoFrameCount] = std::to_string(*count);
      const auto standard = int_of(t.format, "color-standard"), transfer = int_of(t.format, "color-transfer"),
                 range = int_of(t.format, "color-range");
      if (t.format_valid && standard && transfer && range) {
        out[kColorStandard] = std::to_string(*standard);
        out[kColorTransfer] = std::to_string(*transfer);
        out[kColorRange] = std::to_string(*range);
      }
    } else if (t.mime == "text/3gpp-tt") {
      if (const FormatValue* language = t.format.find("language")) languages += language->text + ":";
    }
  }
  if (!languages.empty()) out[kTimedTextLanguages] = languages;
  // In ms, rounded.
  constexpr int64_t kMost = std::numeric_limits<int64_t>::max();
  out[kDuration] = std::to_string((longest > kMost - 500 ? kMost : longest + 500) / 1000);

  if (file.tracks.size() == 1 && has_audio && audio_bitrate && *audio_bitrate >= 0) {
    out[kBitrate] = std::to_string(*audio_bitrate);
  } else {
    // A length of 0 gives an infinity, or NaN with an empty file, which ARM's conversion takes to the largest number, or 0.
    const double rate = double(source_->size()) * 8e6 / double(longest);
    out[kBitrate] = std::to_string(rate != rate ? 0 : rate >= 0x1p63 ? kMost : int64_t(rate));
  }
  if (file.tracks.size() == 1 && out[kMimeType] == "video/x-matroska" && starts_with(file.tracks[0].mime, "audio/")) {
    out[kMimeType] = "audio/x-matroska";
  }
}

// getFrameInternal, up to the first read of FrameDecoder.
bool Retriever::start(int64_t target, int32_t option, std::string* error) {
  decoder_.reset();
  decoded_.clear();
  last_index_ = -1;
  fed_ = false;
  const std::vector<Track>& tracks = extractor_.container().tracks;
  const auto video = std::find_if(tracks.begin(), tracks.end(), [](const Track& t) { return starts_with(t.mime, "video/"); });
  if (video == tracks.end()) {
    *error = "pas de piste vidéo";
    return false;
  }
  if (!video->format_valid) {
    *error = "format de la piste vidéo illisible";
    return false;
  }
  extractor_.unselect_track(track_);
  track_ = size_t(video - tracks.begin());
  if (!extractor_.select_track(track_)) {
    *error = "piste vidéo illisible";
    return false;
  }

  CodecConfig config;
  config.mime = video->mime;
  config.width = int_of(video->format, "width").value_or(0);
  config.height = int_of(video->format, "height").value_or(0);
  config.color_format = kColorYUV420SemiPlanar;
  config.csd0 = bytes_of(video->format, "csd-0");
  config.csd1 = bytes_of(video->format, "csd-1");
  config.csd2 = bytes_of(video->format, "csd-2");
  decoder_ = Decoder::create(config, error);
  if (!decoder_) return false;
  format_ = decoder_->initial_format();

  if (target < 0) target = std::max<int64_t>(extractor_.thumbnail_us(track_), 0);
  to_the_picture_ = option == kSeekClosest || option == kSeekFrameIndex;
  wanted_us_ = -1;
  if (to_the_picture_) {
    if (!extractor_.seek_to_frame(target, option == kSeekFrameIndex, &wanted_us_)) {
      *error = "pas d'image à cet endroit";
      return false;
    }
  } else {
    extractor_.seek_to(target, option == 0 ? SeekMode::kPreviousSync : option == 1 ? SeekMode::kNextSync : SeekMode::kClosestSync);
  }
  return true;
}

// The next access unit to the decoder. An IDR picture is enough, unless a later one is wanted.
bool Retriever::feed(std::string* error) {
  size_t track = 0;
  const Sample* sample = nullptr;
  const Extractor::Status status = extractor_.current(&track, &sample);
  if (status == Extractor::Status::kError) {
    *error = "lecture de la piste impossible";
    return false;
  }
  if (status == Extractor::Status::kEndOfStream) {
    fed_ = true;
    return decoder_->queue({}, 0, kFlagEndOfStream, decoded_, error);
  }
  const Track& t = extractor_.container().tracks[track];
  std::vector<uint8_t> unit;
  if (!read_sample(*source_, t, *sample, unit)) {
    *error = "lecture du fichier impossible";
    return false;
  }
  uint32_t flags = sample->sync ? kFlagKeyFrame : 0;
  const int64_t time = sample->time_us;
  if (!to_the_picture_ && t.mime == "video/avc" && has_idr(unit)) {
    flags |= kFlagEndOfStream;
    fed_ = true;
  }
  extractor_.advance();
  return decoder_->queue(unit, time, flags, decoded_, error);
}

// extractInternal, onOutputReceived and allocVideoFrame.
bool Retriever::next_picture(VideoFrame& out, std::string* error) {
  while (true) {
    while (!decoded_.empty()) {
      const DecodedBuffer b = std::move(decoded_.front());
      decoded_.pop_front();
      if (b.format_change) {
        format_ = b.format;
        continue;
      }
      if (b.data.empty() || (wanted_us_ >= 0 && b.pts_us < wanted_us_)) continue;
      const int32_t w = format_.width, h = format_.height;
      if (w <= 0 || h <= 0 || b.data.size() < size_t(w) * size_t(h) + size_t((w + 1) / 2) * size_t((h + 1) / 2) * 2) {
        *error = "image décodée incomplète";
        return false;
      }
      out = {};
      out.width = out.display_width = w;
      out.height = out.display_height = h;
      const Format& f = extractor_.container().tracks[track_].format;
      const auto sar_w = int_of(f, "sar-width"), sar_h = int_of(f, "sar-height");
      const auto show_w = int_of(f, "display-width"), show_h = int_of(f, "display-height");
      if (sar_w && sar_h && *sar_h != 0) {
        const int64_t across = int64_t(w) * *sar_w;
        if (*sar_w < 0 || across > std::numeric_limits<int32_t>::max()) {
          *error = "proportions de l'image démesurées";
          return false;
        }
        out.display_width = int32_t(across / *sar_h);
      } else if (show_w && show_h && *show_w > 0 && *show_h > 0) {
        out.display_width = *show_w;
        out.display_height = *show_h;
      }
      out.rotation = int_of(f, "rotation-degrees").value_or(0);
      out.pixels.resize(size_t(w) * size_t(h));
      const VideoColors of_the_track{int_of(f, "color-standard").value_or(0), int_of(f, "color-range").value_or(0),
                                     int_of(f, "color-transfer").value_or(0)};
      yuv_to_rgba(b.data.data(), w, h, format_.color_format == kColorYUV420SemiPlanar, picture_colors(format_, of_the_track),
                  out.pixels.data());
      return true;
    }
    if (fed_) {
      *error = "le décodeur n'a pas donné l'image";
      return false;
    }
    if (!feed(error)) return false;
  }
}

bool Retriever::frame_at_time(int64_t time_us, int32_t option, VideoFrame& out, std::string* error) {
  if (option < 0 || option > kSeekFrameIndex) {
    *error = "option inconnue";
    return false;
  }
  return start(time_us, option, error) && next_picture(out, error);
}

bool Retriever::frame_at_index(int32_t index, VideoFrame& out, std::string* error) {
  const bool follows = decoder_ && last_index_ >= 0 && index == last_index_ + 1;
  if (!follows && !start(index, kSeekFrameIndex, error)) return false;
  if (!next_picture(out, error)) return false;
  last_index_ = index;
  return true;
}

}  // namespace aa::bridge::media
