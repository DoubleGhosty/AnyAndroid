#include "framework-bridge/media_recorder.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <span>
#include <system_error>
#include <thread>
#include <vector>

#include "common/clock.h"
#include "common/log.h"
#include "framework-bridge/egl_core.h"

namespace aa::bridge::media {

namespace {

constexpr const char* kTag = "MediaRecorder";
constexpr const char* kAac = "audio/mp4a-latm";
constexpr const char* kAmrNb = "audio/3gpp";

// AudioSource
constexpr size_t kMaxBufferSize = 2048;
constexpr int64_t kAutoRampDurationUs = 300000;
// StagefrightRecorder
constexpr int64_t kSurfaceStartOffsetUs = 100000;
constexpr int64_t kPauseOverlapUs = 30000;
constexpr int32_t kMaxHighSpeedFps = 1000;
// MPEG4Writer
constexpr int64_t kMinStreamableFileSize = 5 * 1024 * 1024;
constexpr auto kNextFileWait = std::chrono::milliseconds(100);
constexpr int64_t kFileOverhead = 3 * 1024 + 256;  // the head, and the room kept for the moov
constexpr int32_t kErrorEndOfStream = -1011, kErrorMalformed = -1007, kErrorUnknown = 1;

int64_t now_us() { return clock::monotonic_nanos() / 1000; }

std::string_view trimmed(std::string_view s) {
  const auto space = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
  while (!s.empty() && space(s.front())) s.remove_prefix(1);
  while (!s.empty() && space(s.back())) s.remove_suffix(1);
  return s;
}

// safe_strtoi64, safe_strtoi32: the whole text, in base 10.
template <typename T>
std::optional<T> integer(std::string_view s) {
  s = trimmed(s);
  if (!s.empty() && s.front() == '+') s.remove_prefix(1);
  T v = 0;
  const auto [end, error] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (error != std::errc() || end != s.data() + s.size()) return std::nullopt;
  return v;
}

std::optional<double> decimal(std::string_view s) {
  const std::string text(trimmed(s));
  if (text.empty()) return std::nullopt;
  char* end = nullptr;
  const double v = std::strtod(text.c_str(), &end);
  if (end != text.c_str() + text.size() || !std::isfinite(v)) return std::nullopt;
  return v;
}

const char* audio_type(int32_t encoder) {
  switch (encoder) {
    case 0:
    case 1: return kAmrNb;
    case 2: return "audio/amr-wb";
    case 3:
    case 4:
    case 5: return kAac;
    case 6: return "audio/vorbis";
    case 7: return "audio/opus";
    default: return "";
  }
}

const char* video_type(int32_t encoder) {
  switch (encoder) {
    case 0:  // the camera's default profile, here none: H.264
    case 2: return "video/avc";
    case 1: return "video/3gpp";
    case 3: return "video/mp4v-es";
    case 4: return "video/x-vnd.on2.vp8";
    case 5: return "video/hevc";
    case 6: return "video/x-vnd.on2.vp9";
    case 7: return "video/dolby-vision";
    case 8: return "video/av01";
    case 9: return "video/apv";
    default: return "";
  }
}

// AACWriter: raw access units, each after its ADTS header.
class AdtsWriter final : public Muxer {
 public:
  explicit AdtsWriter(std::unique_ptr<MuxerSink> sink) : sink_(std::move(sink)) {}

  int64_t add_track(const Format& format) override {
    static constexpr int32_t kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000};
    const FormatValue *rate = format.find("sample-rate"), *channels = format.find("channel-count");
    if (track_ || !rate || !channels) return -1;
    const auto* at = std::find(std::begin(kRates), std::end(kRates), int32_t(rate->number));
    if (at == std::end(kRates) || channels->number < 1 || channels->number > 2) return -1;
    rate_index_ = uint8_t(at - std::begin(kRates));
    channels_ = uint8_t(channels->number);
    track_ = format;
    return 0;
  }
  bool set_orientation(int32_t) override { return true; }
  bool set_location(int32_t, int32_t) override { return true; }
  bool start() override { return track_.has_value(); }

  bool write_sample(size_t, std::span<const uint8_t> data, int64_t, uint32_t flags) override {
    if (failed_) return false;
    if ((flags & kCodecConfig) || data.empty()) return true;
    const size_t length = data.size() + 7;
    if (length > 0x1fff) return false;
    std::vector<uint8_t> unit;
    unit.reserve(length);
    unit.push_back(0xff);
    unit.push_back(0xf1);  // MPEG-4, without CRC
    unit.push_back(uint8_t(1 << 6 | rate_index_ << 2 | channels_ >> 2));  // AAC LC
    unit.push_back(uint8_t((channels_ & 3) << 6 | length >> 11));
    unit.push_back(uint8_t(length >> 3));
    unit.push_back(uint8_t((length & 7) << 5 | 0x1f));  // of variable rate
    unit.push_back(0xfc);
    unit.insert(unit.end(), data.begin(), data.end());
    failed_ = !sink_->write_at(at_, unit);
    at_ += unit.size();
    return !failed_;
  }
  bool stop() override { return at_ > 0 && !failed_; }
  int64_t track_count() const override { return track_ ? 1 : 0; }
  const Format* track_format(size_t) const override { return track_ ? &*track_ : nullptr; }

 private:
  std::unique_ptr<MuxerSink> sink_;
  std::optional<Format> track_;
  uint8_t rate_index_ = 0, channels_ = 0;
  uint64_t at_ = 0;
  bool failed_ = false;
};

// AMRWriter: "#!AMR\n", then the frames as they come.
class AmrWriter final : public Muxer {
 public:
  explicit AmrWriter(std::unique_ptr<MuxerSink> sink) : sink_(std::move(sink)) {}

  int64_t add_track(const Format& format) override {
    const FormatValue *mime = format.find("mime"), *rate = format.find("sample-rate"), *channels = format.find("channel-count");
    if (track_ || !mime || mime->text != kAmrNb || !rate || rate->number != 8000 || !channels || channels->number != 1) return -1;
    static constexpr uint8_t kHeader[] = {'#', '!', 'A', 'M', 'R', '\n'};
    if (!sink_->write_at(0, kHeader)) return -1;
    at_ = sizeof kHeader;
    track_ = format;
    return 0;
  }
  bool set_orientation(int32_t) override { return true; }
  bool set_location(int32_t, int32_t) override { return true; }
  bool start() override { return track_.has_value(); }

  bool write_sample(size_t, std::span<const uint8_t> data, int64_t, uint32_t flags) override {
    if (failed_) return false;
    if ((flags & kCodecConfig) || data.empty()) return true;
    failed_ = !sink_->write_at(at_, data);
    at_ += data.size();
    written_ = true;
    return !failed_;
  }
  bool stop() override { return written_ && !failed_; }
  int64_t track_count() const override { return track_ ? 1 : 0; }
  const Format* track_format(size_t) const override { return track_ ? &*track_ : nullptr; }

 private:
  std::unique_ptr<MuxerSink> sink_;
  std::optional<Format> track_;
  uint64_t at_ = 0;
  bool written_ = false, failed_ = false;
};

struct Track {
  std::unique_ptr<Encoder> encoder;  // used by the track's own thread only
  bool video = false;
  size_t index = 0;  // in the file
  // The rest is with the file's lock.
  std::vector<uint8_t> config;
  bool done = false;  // takes no more samples
  bool got_key_frame = false;
  int64_t bytes = 0, samples = 0;
  int64_t start_us = -1, duration_us = 0;
  int64_t last_us = INT64_MIN;
  int64_t told_us = 0;
};

// Shared with the input surface's thread, which may be in it when the recording goes.
class Core : public std::enable_shared_from_this<Core> {
 public:
  RecorderSettings settings;
  Track sound, pictures;
  bool has_sound = false, has_pictures = false;
  int32_t source_rate = 0;  // the microphone's; the encoder's but for slow motion
  std::unique_ptr<audio::Record> record;
  std::shared_ptr<VideoInput> input;

  bool start(std::unique_ptr<MuxerSink> sink, std::string release, Recording::Notify notify) {
    release_ = std::move(release);
    notify_ = std::move(notify);
    if (!open(std::move(sink))) return false;
    started_us_ = now_us();
    // MPEG4Writer::Track::start: with several tracks, both begin a little later.
    begin_us_ = started_us_ + (has_sound && has_pictures ? kSurfaceStartOffsetUs : 0);
    if (has_sound) {
      if (!record || !record->start()) {
        log::error(kTag, "the microphone does not start");
        return false;
      }
      thread_ = std::thread([this] { sound_loop(); });
    }
    if (has_pictures) {
      input->skip_frames_before(begin_us_);
      input->suspend(false, -1);
    }
    return true;
  }

  void pause() {
    std::lock_guard<std::mutex> guard(pause_lock_);
    if (paused_us_ != 0) return;
    paused_us_ = now_us();
    paused_ = true;
    if (has_pictures) input->suspend(true, paused_us_);
  }

  void resume() {
    std::lock_guard<std::mutex> guard(pause_lock_);
    if (paused_us_ == 0) return;
    const int64_t now = now_us();
    bool all_started = true;
    int64_t latest = 0;
    for (const auto& [has, first] : {std::pair{has_sound, first_sound_us_.load()}, {has_pictures, first_picture_us_.load()}}) {
      if (!has) continue;
      all_started = all_started && first >= 0;
      latest = std::max(latest, first);
    }
    if (all_started) total_paused_us_ += now - std::max(paused_us_, latest) - kPauseOverlapUs;
    offset_us_ = -total_paused_us_;
    paused_us_ = 0;
    if (has_pictures) {
      wants_key_frame_ = true;
      input->set_time_offset(-total_paused_us_);
      input->suspend(false, now);
    }
    paused_ = false;
  }

  bool stop() {
    stop_us_ = now_us();
    if (has_pictures) {
      input->expect_end();
      egl::core_finish_images(*input);
      input->signal_end();
      std::unique_lock<std::mutex> guard(lock_);
      // The encoder only has the queue's few pictures to go through; none when the persistent surface was let go.
      int32_t width = 0, height = 0;
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
      while (!pictures_ended_ && input->default_size(width, height)) {
        if (news_.wait_for(guard, std::chrono::milliseconds(100), [&] { return pictures_ended_; })) break;
        if (std::chrono::steady_clock::now() > until) {
          log::error(kTag, "the last pictures were not encoded");
          break;
        }
      }
    }
    if (thread_.joinable()) thread_.join();
    if (record) record->stop();
    std::unique_lock<std::mutex> guard(lock_);
    bool full = true;
    for (const Track* t : tracks()) {
      full = full && t->start_us >= 0;  // kKeyEmptyTrackMalFormed
      if (!t->done) complete(guard, *t, kErrorEndOfStream);
    }
    sound.done = pictures.done = true;
    next_ = nullptr;
    const bool good = file_ && file_->stop() && full && !failed_;
    file_ = nullptr;
    return good;
  }

  // Nobody is told anything after this, and no picture comes any more.
  void close() {
    std::lock_guard<std::mutex> guard(lock_);
    notify_ = nullptr;
    sound.done = pictures.done = true;
  }

  bool set_next(std::unique_ptr<MuxerSink> sink) {
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (next_) return false;
      next_ = std::move(sink);
    }
    news_.notify_all();
    return true;
  }

  int32_t max_amplitude() {
    watches_amplitude_ = true;
    return amplitude_.exchange(0);
  }

  // The input surface's: a picture, or the end.
  void picture(const std::vector<uint8_t>& nv12, int64_t time_us, bool end) {
    if (wants_key_frame_.exchange(false)) pictures.encoder->request_key_frame();
    encode(pictures, nv12, time_us, end);
    if (!end) {
      int64_t none = -1;
      first_picture_us_.compare_exchange_strong(none, now_us());
      return;
    }
    {
      std::lock_guard<std::mutex> guard(lock_);
      pictures_ended_ = true;
    }
    news_.notify_all();
  }

 private:
  std::vector<Track*> tracks() {
    std::vector<Track*> out;
    if (has_pictures) out.push_back(&pictures);
    if (has_sound) out.push_back(&sound);
    return out;
  }

  bool adts() const { return settings.output_format == kRecordAacAdts; }
  bool amr() const { return settings.output_format == kRecordAmrNbFile; }
  // Of the frames alone (AACWriter, AMRWriter): it says less than MPEG4Writer, and no file follows it.
  bool raw() const { return adts() || amr(); }

  // --- the sound, on its thread ---

  void sound_loop() {
    const size_t frame = record->frame_size();
    std::vector<uint8_t> data(kMaxBufferSize / frame * frame);
    const int64_t rate = source_rate, out_rate = sound.encoder->initial_format().sample_rate;
    int64_t read = 0;       // frames since the microphone started
    int64_t first_us = -1;  // the time of the first of them
    int64_t received = 0;   // frames kept, from begin_us_ on
    int64_t base_us = 0;    // the time of the first of those in the recording
    uint32_t overruns = record->overruns();
    int64_t last_data_us = now_us();
    const auto take = [&](std::vector<uint8_t>& samples, size_t bytes) {
      ramp(std::span(samples).first(bytes), received);
      if (watches_amplitude_) watch(std::span<const uint8_t>(samples).first(bytes));
      const int64_t time_us = base_us + received * 1000000 / out_rate + offset_us_;
      received += int64_t(bytes / frame);
      if (paused_) return;
      int64_t none = -1;
      first_sound_us_.compare_exchange_strong(none, now_us());
      encode(sound, std::span<const uint8_t>(samples).first(bytes), time_us, false);
    };
    for (;;) {
      const int64_t stop_us = stop_us_;
      size_t bytes = record->read(data.data(), data.size());
      if (bytes == 0) {
        if (record->dead()) {
          log::error(kTag, "the microphone went away");
          tell(kRecorderEventError, kErrorUnknown, 0);
          break;
        }
        // What the microphone heard before the end is still on its way.
        if (stop_us > 0 && now_us() - std::max(last_data_us, stop_us) > 500000) break;
        record->wait(data.size() / frame, 20);
        continue;
      }
      last_data_us = now_us();
      if (first_us < 0) {
        int64_t frames = 0, when = 0;
        first_us = record->timestamp(frames, when) ? when / 1000 - frames * 1000000 / rate : last_data_us - int64_t(bytes / frame) * 1000000 / rate;
      }
      if (const uint32_t n = record->overruns(); n != overruns) {
        overruns = n;
        lost(rate, frame, first_us, read, received, take);
      }
      int64_t at_us = first_us + read * 1000000 / rate;
      read += int64_t(bytes / frame);
      if (received == 0) {
        // Not before the recording's beginning.
        const int64_t early = (begin_us_ - at_us) * rate / 1000000;
        if (early > 0) {
          const size_t skip = std::min(size_t(early) * frame, bytes);
          bytes -= skip;
          if (bytes == 0) continue;
          std::memmove(data.data(), data.data() + skip, bytes);
          at_us += early * 1000000 / rate;
        }
        base_us = std::max<int64_t>(at_us - begin_us_, 0);
      }
      if (stop_us > 0) {
        const int64_t kept = std::max<int64_t>((stop_us - at_us) * rate / 1000000, 0);
        const bool last = kept < int64_t(bytes / frame);
        bytes = std::min(bytes, size_t(kept) * frame);
        if (bytes > 0) take(data, bytes);
        if (last) break;
        continue;
      }
      take(data, bytes);
    }
    encode(sound, {}, 0, true);
  }

  // What the recording buffer had no room for becomes silence, at most ten seconds of it at once.
  template <typename Take>
  void lost(int64_t rate, size_t frame, int64_t first_us, int64_t& read, int64_t received, const Take& take) {
    int64_t frames = 0, when = 0;
    if (!record->timestamp(frames, when)) return;
    const int64_t due = (when / 1000 - first_us) * rate / 1000000;
    int64_t missing = std::min(due - int64_t(record->available()) - read, rate * 10);
    if (missing <= rate / 50) return;
    log::warn(kTag, "Lost audio record data: " + std::to_string(missing) + " frames");
    read += missing;
    if (received == 0) return;
    std::vector<uint8_t> silence(kMaxBufferSize / frame * frame);
    while (missing > 0) {
      const size_t bytes = std::min(size_t(missing) * frame, silence.size());
      std::fill(silence.begin(), silence.end(), uint8_t(0));
      take(silence, bytes);
      missing -= int64_t(bytes / frame);
    }
  }

  // AudioSource::rampVolume.
  void ramp(std::span<uint8_t> samples, int64_t from) const {
    const int64_t length = kAutoRampDurationUs * source_rate / 1000000;
    const size_t frame = record->frame_size();
    for (size_t at = 0; at + frame <= samples.size() && from < length; at += frame, ++from) {
      const int32_t gain = int32_t((from << 14) / length);
      for (size_t c = 0; c < frame; c += 2) {
        int16_t v;
        std::memcpy(&v, samples.data() + at + c, 2);
        v = int16_t((int32_t(v) * gain) >> 14);
        std::memcpy(samples.data() + at + c, &v, 2);
      }
    }
  }

  void watch(std::span<const uint8_t> samples) {
    int32_t loudest = 0;
    for (size_t at = 0; at + 2 <= samples.size(); at += 2) {
      int16_t v;
      std::memcpy(&v, samples.data() + at, 2);
      loudest = std::max(loudest, std::min(std::abs(int32_t(v)), 32767));
    }
    int32_t before = amplitude_;
    while (before < loudest && !amplitude_.compare_exchange_weak(before, loudest)) {
    }
  }

  // --- the file ---

  void encode(Track& t, std::span<const uint8_t> data, int64_t time_us, bool end) {
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (t.done) return;
    }
    std::deque<DecodedBuffer> out;
    std::string error;
    const bool good = t.encoder->queue(data, time_us, end ? kFlagEndOfStream : 0, out, &error);
    for (const DecodedBuffer& b : out) {
      if (!b.format_change && !b.data.empty()) write(t, b);
    }
    if (good) return;
    log::error(kTag, error);
    fail(t, kErrorUnknown);
  }

  void fail(Track& t, int32_t extra) {
    {
      std::lock_guard<std::mutex> guard(lock_);
      if (t.done) return;
      t.done = failed_ = true;
    }
    tell(kRecorderEventError, kErrorUnknown, extra);
  }

  void tell(int32_t event, int32_t what, int32_t extra) {
    std::unique_lock<std::mutex> guard(lock_);
    tell(guard, event, what, extra);
  }
  // Without the lock during the call.
  void tell(std::unique_lock<std::mutex>& guard, int32_t event, int32_t what, int32_t extra) {
    const Recording::Notify notify = notify_;
    if (!notify) return;
    guard.unlock();
    notify(event, what, extra);
    guard.lock();
  }
  void complete(std::unique_lock<std::mutex>& guard, const Track& t, int32_t status) {
    if (!raw()) tell(guard, kRecorderTrackInfo, int32_t((t.index + 1) << 28 | kTrackInfoCompletion), status);
  }

  // A file of these tracks. With the lock, or before anything runs.
  bool open(std::unique_ptr<MuxerSink> sink) {
    if (adts()) {
      file_ = std::make_unique<AdtsWriter>(std::move(sink));
    } else if (amr()) {
      file_ = std::make_unique<AmrWriter>(std::move(sink));
    } else {
      file_ = Muxer::create(settings.output_format == kRecordThreeGpp ? Muxer::kThreeGpp : Muxer::kMpeg4, std::move(sink), release_);
    }
    if (!file_) return false;
    for (Track* t : tracks()) {
      // Its configuration comes as a sample.
      OutputFormat format = t->encoder->initial_format();
      format.csd0.clear();
      format.csd1.clear();
      Format track = encoded_format(format);
      const int32_t scale = t->video ? settings.video_time_scale : settings.audio_time_scale;
      if (scale > 0) track.set_int32("time-scale", scale);
      const int64_t index = file_->add_track(track);
      if (index < 0) return false;
      t->index = size_t(index);
      t->got_key_frame = false;
      t->bytes = t->samples = t->duration_us = t->told_us = 0;
      t->start_us = -1;
    }
    start_us_ = -1;
    told_approaching_ = false;
    if (settings.rotation != 0 && !file_->set_orientation(settings.rotation)) return false;
    if (settings.latitude_x10000 && settings.longitude_x10000 && !file_->set_location(*settings.latitude_x10000, *settings.longitude_x10000)) {
      return false;
    }
    if (!file_->start()) return false;
    for (const Track* t : tracks()) {
      if (!t->config.empty()) file_->write_sample(t->index, t->config, 0, Muxer::kCodecConfig);
    }
    return true;
  }

  bool streamable() const { return settings.max_file_size >= kMinStreamableFileSize; }

  int64_t estimated_size() {
    int64_t size = kFileOverhead;
    for (const Track* t : tracks()) size += t->bytes + (streamable() ? 0 : t->samples * (t->video ? 24 : 5));
    return size + (streamable() ? 0 : 1024);
  }

  // MPEG4Writer::switchFd and its kWhatSwitch: whether the next file has begun.
  bool switch_file(std::unique_lock<std::mutex>& guard) {
    const uint64_t mine = files_;
    // The other track goes on meanwhile, and may be the one that changes the file.
    if (!news_.wait_for(guard, kNextFileWait, [&] { return next_ || files_ != mine; })) return false;
    if (files_ != mine) return true;
    if (!file_->stop()) log::error(kTag, "the file before the next one is malformed");
    ++files_;
    if (!open(std::move(next_))) {
      failed_ = true;
      return false;
    }
    if (has_pictures) wants_key_frame_ = true;
    news_.notify_all();
    tell(guard, kRecorderEventInfo, kInfoNextFileStarted, 0);
    return true;
  }

  // MPEG4Writer::Track::threadEntry, AACWriter::threadFunc and AMRWriter::threadFunc: one sample.
  void write(Track& t, const DecodedBuffer& b) {
    std::unique_lock<std::mutex> guard(lock_);
    if (t.done || !file_) return;
    if (b.flags & kFlagCodecConfig) {
      t.config = b.data;
      file_->write_sample(t.index, b.data, 0, Muxer::kCodecConfig);
      return;
    }
    const auto end = [&](int32_t info) {
      t.done = true;
      tell(guard, kRecorderEventInfo, info, 0);
      complete(guard, t, 0);
    };
    const bool key = (b.flags & kFlagKeyFrame) != 0;
    if (t.video && !t.got_key_frame && !key) return;
    t.bytes += int64_t(b.data.size()) + (adts() ? 7 : t.video ? 4 : 0);
    ++t.samples;
    if (settings.max_file_size > 0) {
      const int64_t limit = settings.max_file_size;
      const int64_t size = raw() ? t.bytes : estimated_size();
      if (size >= (streamable() && !raw() ? limit / 100 * 95 : limit)) {
        if (raw() || !switch_file(guard)) end(kInfoMaxFileSize);
        return;
      }
      if (!raw() && !told_approaching_ && size >= limit / 100 * 90) {
        told_approaching_ = true;
        tell(guard, kRecorderEventInfo, kInfoFileSizeApproaching, 0);
        if (t.done || !file_) return;
      }
    }
    // The pauses' overlap may give two samples the same time.
    int64_t time_us = b.pts_us;
    if (t.last_us != INT64_MIN) time_us = std::max(time_us, t.last_us + 1);
    if (start_us_ < 0) start_us_ = time_us;
    if (settings.max_duration_us > 0) {
      const auto over = [&](const Track* other) { return other->duration_us >= settings.max_duration_us; };
      const auto all = tracks();
      // AMRWriter looks at the time of the sample it is about to write.
      if (std::any_of(all.begin(), all.end(), over) || (amr() && time_us >= settings.max_duration_us)) return end(kInfoMaxDuration);
    }
    if (!file_->write_sample(t.index, b.data, time_us, key || !t.video ? uint32_t(Muxer::kSyncFrame) : 0u)) {
      t.done = failed_ = true;
      return tell(guard, kRecorderEventError, kErrorUnknown, kErrorMalformed);
    }
    t.got_key_frame = true;
    t.last_us = time_us;
    if (t.start_us < 0) t.start_us = time_us;
    t.duration_us = time_us - std::min(start_us_, t.start_us);
    if (settings.track_status_us > 0 && !raw() && t.duration_us - t.told_us >= settings.track_status_us) {
      const int64_t told = t.duration_us - t.told_us;
      t.told_us = t.duration_us;
      tell(guard, kRecorderTrackInfo, int32_t((t.index + 1) << 28 | kTrackInfoProgress), int32_t(told / 1000));
    }
  }

  std::string release_;
  std::thread thread_;
  int64_t started_us_ = 0, begin_us_ = 0;  // set before the threads
  std::atomic<int64_t> stop_us_{0};

  std::mutex pause_lock_;
  int64_t paused_us_ = 0, total_paused_us_ = 0;
  std::atomic<bool> paused_{false};
  std::atomic<int64_t> offset_us_{0};
  std::atomic<int64_t> first_sound_us_{-1}, first_picture_us_{-1};
  std::atomic<bool> wants_key_frame_{false};

  std::atomic<bool> watches_amplitude_{false};
  std::atomic<int32_t> amplitude_{0};

  std::mutex lock_;  // the file's: what follows, and the tracks' counts
  std::condition_variable news_;
  Recording::Notify notify_;
  std::unique_ptr<Muxer> file_;
  std::unique_ptr<MuxerSink> next_;
  uint64_t files_ = 0;
  int64_t start_us_ = -1;
  bool told_approaching_ = false, failed_ = false, pictures_ended_ = false;
};

class RecordingImpl final : public Recording {
 public:
  explicit RecordingImpl(std::shared_ptr<Core> core) : core_(std::move(core)) {}
  ~RecordingImpl() override {
    if (started_ && !stopped_) stop();
    core_->close();
    if (core_->input) core_->input->stop();
  }

  bool has_sound() const override { return core_->has_sound; }
  audio::RecordParams sound_params() const override {
    audio::RecordParams p;
    if (!core_->has_sound) return p;
    p.sample_rate = uint32_t(core_->source_rate);
    p.channels = uint32_t(core_->sound.encoder->initial_format().channels);
    p.format = audio::Format::kPcm16;
    size_t notification = 0;
    // Two seconds: a busy PC may keep the recording's thread waiting.
    p.frame_count = audio::record_frame_count(p.sample_rate, size_t(p.sample_rate) * 2, notification);
    return p;
  }
  void set_sound(std::unique_ptr<audio::Record> record) override { core_->record = std::move(record); }

  bool start(std::unique_ptr<MuxerSink> file, std::string release, Notify notify) override {
    started_ = core_->start(std::move(file), std::move(release), std::move(notify));
    return started_;
  }
  void pause() override { core_->pause(); }
  void resume() override { core_->resume(); }
  bool stop() override {
    if (!started_ || stopped_) return false;
    stopped_ = true;
    return core_->stop();
  }
  bool set_next_file(std::unique_ptr<MuxerSink> file) override { return core_->set_next(std::move(file)); }
  int32_t max_amplitude() override { return core_->has_sound ? core_->max_amplitude() : 0; }

 private:
  std::shared_ptr<Core> core_;
  bool started_ = false, stopped_ = false;
};

// The encoder of `type` for `request`, or null and why.
std::unique_ptr<Encoder> encoder_for(const std::string& type, const EncoderRequest& request, EncoderConfig& config, std::string* error) {
  std::string why;
  if (!encoder_available(type, &why)) {
    if (error) *error = "pas d'encodeur " + type + (why.empty() ? "" : " : " + why);
    return nullptr;
  }
  auto asked = encoder_config(type, request, error);
  if (!asked) return nullptr;
  config = *asked;
  return Encoder::create(config, error);
}

}  // namespace

int32_t RecorderSettings::set_parameters(std::string_view text) {
  for (;;) {
    const size_t equal = text.find('=');
    if (equal == std::string_view::npos) return kRecorderBadValue;
    const std::string_view key = trimmed(text.substr(0, equal));
    if (key.empty()) return kRecorderBadValue;
    const size_t end = text.find(';', equal + 1);
    const std::string_view value = text.substr(equal + 1, end == std::string_view::npos ? end : end - equal - 1);
    if (set_parameter(key, value) != kRecorderOk) return kRecorderBadValue;
    if (end == std::string_view::npos) return kRecorderOk;
    text.remove_prefix(end + 1);
  }
}

int32_t RecorderSettings::set_parameter(std::string_view key, std::string_view value) {
  // Its value in [low, high], or refused.
  const auto number = [&](int32_t& to, int32_t low, int32_t high) {
    const auto v = integer<int32_t>(value);
    if (!v || *v < low || *v > high) return kRecorderBadValue;
    to = *v;
    return kRecorderOk;
  };
  const auto place = [&](std::optional<int32_t>& to, int64_t most) {
    const auto v = integer<int64_t>(value);
    if (!v || *v < -most || *v > most) return kRecorderBadValue;
    to = int32_t(*v);
    return kRecorderOk;
  };
  // 0 or less: no limit; one this small makes no sense.
  const auto limit = [&](int64_t& to, int64_t unit, int64_t too_small) {
    const auto v = integer<int64_t>(value);
    if (!v || *v > INT64_MAX / unit) return kRecorderBadValue;
    if (*v > 0 && *v * unit <= too_small) return kRecorderBadValue;
    to = std::max<int64_t>(*v, 0) * unit;
    return kRecorderOk;
  };
  constexpr int32_t kMost = INT32_MAX, kLeast = INT32_MIN;
  int32_t unused = 0;
  if (key == "max-duration") return limit(max_duration_us, 1000, 100000);
  if (key == "max-filesize") return limit(max_file_size, 1, 1024);
  if (key == "param-geotag-latitude") return place(latitude_x10000, 900000);
  if (key == "param-geotag-longitude") return place(longitude_x10000, 1800000);
  if (key == "param-movie-time-scale") return number(movie_time_scale, 600, 96000);
  if (key == "param-use-64bit-offset") return number(unused, kLeast, kMost);
  if (key == "interleave-duration-us") return number(unused, 500001, 9999999);
  if (key == "param-track-time-status") {
    const auto v = integer<int64_t>(value);
    if (!v || *v < 20000) return kRecorderBadValue;
    track_status_us = *v;
    return kRecorderOk;
  }
  if (key == "audio-param-sampling-rate") return number(sample_rate, 1, kMost);
  if (key == "audio-param-number-of-channels") return number(channels, 1, 2);
  if (key == "audio-param-encoding-bitrate") return number(audio_bitrate, 1, kMost);
  if (key == "audio-param-time-scale") return number(audio_time_scale, 600, 96000);
  if (key == "video-param-encoding-bitrate") return number(video_bitrate, 1, kMost);
  if (key == "video-param-bitrate-mode") return number(video_bitrate_mode, -1, kMost);
  if (key == "video-param-encoding-quality") return number(video_quality, 0, 100);
  if (key == "video-param-rotation-angle-degrees") {
    if (number(unused, 0, kMost) != kRecorderOk || unused % 90 != 0) return kRecorderBadValue;
    rotation = unused % 360;
    return kRecorderOk;
  }
  if (key == "video-param-i-frames-interval") return number(key_interval_s, kLeast, kMost);
  if (key == "video-param-encoder-profile") return number(video_profile, kLeast, kMost);
  if (key == "video-param-encoder-level") return number(video_level, kLeast, kMost);
  if (key == "video-param-camera-id") return number(unused, 0, kMost);
  if (key == "video-param-time-scale") return number(video_time_scale, 600, 60000);
  if (key == "time-lapse-enable") {
    if (number(unused, 0, 1) != kRecorderOk) return kRecorderBadValue;
    capture_fps_enabled = unused != 0;
    return kRecorderOk;
  }
  if (key == "time-lapse-fps") {
    const auto v = decimal(value);
    if (!v || !(*v >= 1.0 / 86400)) return kRecorderBadValue;
    capture_fps = *v;
    return kRecorderOk;
  }
  if (key == "log-session-id") {
    log_session = std::string(value);
    return kRecorderOk;
  }
  log::error(kTag, "setParameter: failed to find key " + std::string(key));
  return kRecorderBadValue;
}

std::unique_ptr<Recording> Recording::create(const RecorderSettings& settings, bool sound, std::shared_ptr<VideoInput> pictures,
                                             std::string* error) {
  const auto refused = [&](std::string why) -> std::unique_ptr<Recording> {
    if (error) *error = std::move(why);
    return nullptr;
  };
  auto core = std::make_shared<Core>();
  core->settings = settings;
  RecorderSettings& s = core->settings;
  const bool adts = s.output_format == kRecordAacAdts, amr = s.output_format == kRecordAmrNbFile;
  if (!adts && !amr && s.output_format != kRecordThreeGpp && s.output_format != kRecordMpeg4) {
    return refused("format de fichier " + std::to_string(s.output_format) + " : seuls MP4, 3GPP, ADTS et AMR à bande étroite s'écrivent ici");
  }
  if (adts && (pictures || s.audio_encoder < kRecordAac || s.audio_encoder > 5)) return refused("un fichier ADTS n'a que de l'AAC");
  if (amr && (pictures || (s.audio_encoder != 0 && s.audio_encoder != kRecordAmrNb))) return refused("un fichier AMR n'a que de l'AMR");
  core->has_pictures = pictures != nullptr;

  if (pictures) {
    const std::string type = video_type(s.video_encoder);
    if (s.frame_rate < 0) s.frame_rate = 30;
    if (s.capture_fps_enabled && !(s.capture_fps > 0)) return refused("pas de fréquence de capture");
    s.capture_fps = std::min(s.capture_fps, 100000.0);
    EncoderRequest r;
    if (!s.capture_fps_enabled && encoder_available(type)) {
      const EncoderLimits& limits = encoder_limits(type);
      s.width = std::clamp(s.width, limits.min_width, limits.max_width);
      s.height = std::clamp(s.height, limits.min_height, limits.max_height);
      s.video_bitrate = std::clamp(s.video_bitrate, limits.min_bitrate, limits.max_bitrate);
    }
    r.numbers = {{"width", s.width}, {"height", s.height}, {"bitrate", s.video_bitrate}, {"frame-rate", s.frame_rate},
                 {"i-frame-interval", s.key_interval_s}, {"color-format", kColorSurface}, {"create-input-buffers-suspended", 1}};
    if (s.video_bitrate_mode >= 0) r.numbers["bitrate-mode"] = s.video_bitrate_mode;
    if (s.video_quality >= 0) r.numbers["quality"] = s.video_quality;
    if (s.video_profile > 0) r.numbers["profile"] = s.video_profile;
    if (s.video_level > 0) r.numbers["level"] = s.video_level;
    if (s.capture_fps_enabled) r.numbers["capture-rate"] = s.capture_fps;
    EncoderConfig config;
    core->pictures.video = true;
    core->pictures.encoder = encoder_for(type, r, config, error);
    if (!core->pictures.encoder) return nullptr;
    core->pictures.encoder->take_nv12();
    core->input = std::move(pictures);
    core->input->configure(video_input_options(config, r));
  }

  core->has_sound = sound && s.records_sound();
  if (core->has_sound) {
    const std::string type = audio_type(s.audio_encoder);
    if ((type == kAac || type == kAmrNb) && encoder_available(type)) {
      const EncoderLimits& limits = encoder_limits(type);
      // clipAudioSampleRate, clipNumberOfAudioChannels, clipAudioBitRate.
      const auto rate = std::lower_bound(limits.sample_rates.begin(), limits.sample_rates.end(), s.sample_rate);
      const int32_t taken = rate == limits.sample_rates.end() ? limits.sample_rates.back() : *rate;
      if (taken != s.sample_rate) {
        log::warn(kTag, "Intended audio sample rate (" + std::to_string(s.sample_rate) + ") will be set to (" + std::to_string(taken) + ")");
        s.sample_rate = taken;
      }
      s.channels = std::clamp(s.channels, limits.channel_counts.front(), limits.channel_counts.back());
      s.audio_bitrate = std::clamp(s.audio_bitrate, limits.min_bitrate, limits.max_bitrate);
    }
    core->source_rate = s.sample_rate;
    if (s.capture_fps_enabled) {
      // Slow motion: more sound for as long a film.
      const double wanted = (double(s.sample_rate) * s.capture_fps + s.frame_rate / 2) / std::max(s.frame_rate, 1);
      if (wanted < s.sample_rate || wanted > 192000) return refused("fréquence du son au ralenti hors limites");
      core->source_rate = int32_t(wanted);
    }
    EncoderRequest r;
    r.numbers = {{"sample-rate", s.sample_rate}, {"channel-count", s.channels}, {"bitrate", s.audio_bitrate}};
    if (type == kAac) r.numbers["aac-profile"] = s.audio_encoder == 4 ? 5 : s.audio_encoder == 5 ? 39 : 2;
    EncoderConfig config;
    core->sound.encoder = encoder_for(type, r, config, error);
    if (!core->sound.encoder) return nullptr;
  }
  if (!core->has_sound && !core->has_pictures) return refused("rien à enregistrer");

  // The pictures drawn before the start are left out, by the input's thread.
  if (core->input) {
    core->input->start([weak = std::weak_ptr<Core>(core)](std::vector<uint8_t> nv12, int64_t time_us, bool end) {
      if (const auto c = weak.lock()) c->picture(nv12, time_us, end);
    });
  }
  return std::make_unique<RecordingImpl>(std::move(core));
}

}  // namespace aa::bridge::media
