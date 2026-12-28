#include "framework-bridge/file_player.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "common/log.h"
#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/media_codec_mf.h"

namespace aa::bridge {

namespace {

constexpr int64_t kNever = std::numeric_limits<int64_t>::max();
constexpr int64_t kTwoRefreshes = 2 * 16'666'667;  // onDrainVideoQueue's lead, at 60 Hz
constexpr int64_t kTooLate = 40'000'000;
constexpr size_t kPicturesAhead = 4;
constexpr int64_t kClockTolerance = 30'000;  // µs between the sound and the clock before it is set again
constexpr int32_t kSeekClosest = 3;          // MediaPlayer.SEEK_CLOSEST
// media_error_type, media_info_type, utils/Errors.h.
constexpr int32_t kMediaErrorUnknown = 1, kInfoPlayAudioError = 804, kInfoPlayVideoError = 805;
constexpr int32_t kUnknownError = std::numeric_limits<int32_t>::min();

void log_line(const std::string& line) {
  aa::log::write_standard(2, line);
}

int32_t int_of(const media::Format& f, const char* key, int32_t otherwise = 0) {
  const media::FormatValue* v = f.find(key);
  return v ? int32_t(v->number) : otherwise;
}

std::vector<uint8_t> bytes_of(const media::Format& f, const char* key) {
  const media::FormatValue* v = f.find(key);
  return v ? v->bytes : std::vector<uint8_t>();
}

// NuPlayer::updateVideoSize; `decoded`: the decoder's output format once it is known.
void display_size(const media::Format& input, const media::OutputFormat* decoded, int32_t& width, int32_t& height) {
  int64_t w = decoded ? decoded->width : int_of(input, "width"), h = decoded ? decoded->height : int_of(input, "height");
  const int64_t sar_w = int_of(input, "sar-width"), sar_h = int_of(input, "sar-height");
  const int64_t show_w = int_of(input, "display-width"), show_h = int_of(input, "display-height");
  if (sar_w > 0 && sar_h > 0) {
    w = w * sar_w / sar_h;
  } else if (show_w > 0 && show_h > 0 && w > 0 && h > 0) {
    if (h * show_w / show_h > w) h = w * show_h / show_w;
    else w = h * show_w / show_h;
  }
  const int32_t turned = int_of(input, "rotation-degrees");
  if (turned == 90 || turned == 270) std::swap(w, h);
  if (w <= 0 || h <= 0) w = h = 0;
  width = int32_t(w), height = int32_t(h);
}

// An extractor over one track of `container`.
std::unique_ptr<media::Extractor> alone(const std::shared_ptr<media::ByteSource>& source, media::Track track) {
  media::Container one;
  one.tracks.push_back(std::move(track));
  auto extractor = std::make_unique<media::Extractor>(source, std::move(one));
  extractor->select_track(0);
  return extractor;
}

bool is_video(const media::Track& t) { return t.mime.rfind("video/", 0) == 0; }

struct Picture {
  std::vector<uint8_t> data;
  media::OutputFormat format;
  int64_t pts_us = 0;
};

// One track on its way through its decoder.
struct Stream {
  std::unique_ptr<media::Extractor> in;  // null: the file has none
  std::unique_ptr<media::Decoder> decoder;
  std::deque<media::DecodedBuffer> out;
  bool fed = false;   // the end was given to the decoder
  bool over = false;  // and came out of it
  bool bad = false;   // it cannot be decoded

  const media::Format& format() const { return in->container().tracks[0].format; }
  bool usable() const { return in && !bad; }

  bool open(std::string* why) {
    media::CodecConfig config;
    config.mime = in->container().tracks[0].mime;
    config.sample_rate = int_of(format(), "sample-rate");
    config.channels = int_of(format(), "channel-count");
    if (const auto* delay = format().find("encoder-delay")) config.encoder_delay = int32_t(delay->number);
    if (const auto* padding = format().find("encoder-padding")) config.encoder_padding = int32_t(padding->number);
    config.width = int_of(format(), "width");
    config.height = int_of(format(), "height");
    config.color_format = media::kColorYUV420SemiPlanar;
    config.csd0 = bytes_of(format(), "csd-0");
    config.csd1 = bytes_of(format(), "csd-1");
    config.csd2 = bytes_of(format(), "csd-2");
    decoder = media::Decoder::create(config, why);
    return decoder != nullptr;
  }

  // A format of the decoder's with the colours the file gives where the stream says nothing
  // (NuPlayer configures its decoder with the track's format).
  media::OutputFormat with_colors(const media::OutputFormat& decoded) const {
    return buffer_format(decoded, {int_of(format(), "color-standard"), int_of(format(), "color-range"), int_of(format(), "color-transfer")});
  }

  // The next access unit, or the end, to the decoder.
  bool feed(std::string* why) {
    const media::Sample* sample = nullptr;
    const auto status = in->current(nullptr, &sample);
    if (status == media::Extractor::Status::kError) {
      *why = "lecture de la piste impossible";
      return false;
    }
    if (status == media::Extractor::Status::kEndOfStream) {
      fed = true;
      if (!decoder->queue({}, 0, media::kFlagEndOfStream, out, why)) return false;
      if (out.empty() || !out.back().eos) {
        media::DecodedBuffer end;
        end.eos = true;
        out.push_back(std::move(end));
      }
      return true;
    }
    std::vector<uint8_t> unit;
    if (!media::read_sample(in->source(), in->container().tracks[0], *sample, unit)) {
      *why = "lecture du fichier impossible";
      return false;
    }
    const int64_t time = sample->time_us;
    const uint32_t flags = sample->sync ? media::kFlagKeyFrame : 0;
    in->advance();
    return decoder->queue(unit, time, flags, out, why);
  }

  void flush() {
    if (decoder) decoder->flush();
    media::drop_decoded(out);
    fed = over = false;
  }
};

}  // namespace

struct FilePlayer::State {
  struct Seek {
    int64_t time_us = 0;
    int32_t mode = 0;
    bool notify = false;
  };

  // Set before the thread starts.
  int64_t duration = -1;  // unknown
  int64_t last_us() const { return duration < 0 ? INT64_MAX : duration; }
  Listener listener;

  mutable std::mutex lock;
  std::condition_variable changed;
  bool dirty = false, closed = false;
  bool started = false;  // NuPlayer's mStarted: playing, or paused with a picture
  bool playing = false, looping = false, ended = false;
  std::optional<Seek> seek, queued;  // the one under way, the one that waits for its end
  int64_t seek_position = 0;
  std::shared_ptr<VideoOutput> output;
  std::shared_ptr<audio::Track> track;  // replaced by the thread only
  float volume[2] = {1, 1};
  // The clock: at real_ns the media time was media_us; it stands still when real_ns < 0.
  int64_t media_us = 0, real_ns = -1;

  // The thread's own.
  Stream sound, video;
  std::shared_ptr<VideoOutput> showing;
  bool seek_begun = false;
  bool fresh = true;  // nothing played since the start or the last seek
  std::vector<uint8_t> pcm;
  size_t pcm_at = 0;
  media::OutputFormat pcm_format;
  int64_t sound_base = -1;  // media time of the track's first frame
  std::deque<Picture> pictures;
  media::OutputFormat picture_format;
  int64_t skip_until = -1;
  bool first_shown = false, rendering_started = false;
  int64_t last_picture = -1;

  // --- With the lock ---------------------------------------------------------------------------

  int64_t now_us() const { return real_ns < 0 ? media_us : media_us + (clock::monotonic_nanos() - real_ns) / 1000; }

  void hold() {
    media_us = now_us();
    real_ns = -1;
    if (track) track->pause();
  }

  void wake() {
    dirty = true;
    changed.notify_all();
  }

  void ask_seek(const Seek& s) {
    hold();
    seek_position = std::clamp<int64_t>(s.time_us, 0, last_us());
    media_us = seek_position;
    (seek ? queued : seek) = s;
  }

  // What the sound track still has to play, in frames.
  uint32_t unplayed() const { return track ? uint32_t(track->written_frames()) - track->cursor() : 0; }

  int64_t sound_time() const { return sound_base + int64_t(track->cursor()) * 1'000'000 / track->params().sample_rate; }

  // --- The thread, without the lock ------------------------------------------------------------

  bool video_active() const { return showing && video.usable(); }

  void emit(Event event, int32_t a = 0, int32_t b = 0) {
    if (listener) listener(event, a, b);
  }

  void failed(Stream& stream, const std::string& why) {
    const bool audio = &stream == &sound;
    log_line("E/NuPlayer: " + std::string(audio ? "audio" : "vidéo") + " : " + why + "\n");
    stream.bad = true;
    stream.decoder.reset();
    if (audio ? video_active() : sound.usable()) {
      emit(Event::kInfo, audio ? kInfoPlayAudioError : kInfoPlayVideoError, kUnknownError);
      return;
    }
    {
      std::lock_guard<std::mutex> guard(lock);
      hold();
      playing = false;
    }
    emit(Event::kError, kMediaErrorUnknown, kUnknownError);
  }

  // The decoded sound as 16-bit frames of one or two channels, on a track of their format.
  void take_sound(media::DecodedBuffer&& b) {
    const int32_t channels = std::max(1, pcm_format.channels);
    if (channels > 2) {  // the mixer is stereo: the first two
      const size_t frames = b.data.size() / 2 / size_t(channels);
      pcm.resize(frames * 4);
      for (size_t i = 0; i < frames; ++i) std::memcpy(pcm.data() + i * 4, b.data.data() + i * 2 * size_t(channels), 4);
    } else {
      pcm = std::move(b.data);
    }
    pcm_at = 0;
    const uint32_t rate = uint32_t(std::max(1, pcm_format.sample_rate)), kept = uint32_t(std::min(channels, 2));
    std::lock_guard<std::mutex> guard(lock);
    if (!track || track->params().sample_rate != rate || track->params().channels != kept) {
      if (track) audio::release_track(track);
      audio::TrackParams params;
      params.sample_rate = rate;
      params.channels = kept;
      params.frame_count = rate / 2;
      track = audio::create_track(params);
      track->set_volume(volume[0], volume[1]);
      if (real_ns >= 0) track->start();
      sound_base = -1;
    }
    if (sound_base < 0) sound_base = b.pts_us;
  }

  // Keeps the track full; whether something was done.
  bool feed_sound() {
    if (!sound.usable()) return false;
    std::string why;
    if (!sound.decoder) {
      if (!sound.open(&why)) {
        failed(sound, why);
        return true;
      }
      pcm_format = sound.decoder->initial_format();
    }
    bool worked = false;
    for (int i = 0; i < 16; ++i) {
      if (pcm_at < pcm.size()) {
        const size_t n = track->write(pcm.data() + pcm_at, pcm.size() - pcm_at);
        pcm_at += n;
        worked = worked || n > 0;
        if (pcm_at < pcm.size()) break;  // full
      } else if (!sound.out.empty()) {
        media::DecodedBuffer b = std::move(sound.out.front());
        sound.out.pop_front();
        if (b.format_change) pcm_format = b.format;
        else {
          if (b.eos) sound.over = true;
          if (!b.data.empty()) take_sound(std::move(b));  // MP3: the end carries sound too
        }
        worked = true;
      } else if (sound.fed) {
        break;
      } else if (!sound.feed(&why)) {
        failed(sound, why);
        return true;
      } else {
        worked = true;
      }
    }
    return worked;
  }

  // One access unit when pictures are wanted; whether something was done.
  bool feed_video() {
    if (!video_active()) return false;
    std::string why;
    if (!video.decoder) {
      if (!video.open(&why)) {
        failed(video, why);
        return true;
      }
      picture_format = video.with_colors(video.decoder->initial_format());
    }
    while (!video.out.empty()) {
      media::DecodedBuffer b = std::move(video.out.front());
      video.out.pop_front();
      if (b.format_change) {
        picture_format = video.with_colors(b.format);
        int32_t w = 0, h = 0;
        display_size(video.format(), &picture_format, w, h);
        emit(Event::kVideoSize, w, h);
        continue;
      }
      if (b.eos) video.over = true;
      if (!b.data.empty() && b.pts_us >= skip_until) {
        skip_until = -1;
        pictures.push_back({std::move(b.data), picture_format, b.pts_us});
      }
    }
    if (video.fed || pictures.size() >= kPicturesAhead) return false;
    if (!video.feed(&why)) failed(video, why);
    return true;
  }

  // Hands over the pictures that are due; when the next one will be.
  int64_t show_pictures() {
    while (!pictures.empty() && showing) {
      const int64_t now = clock::monotonic_nanos();
      int64_t when = now;
      bool played;
      {
        std::lock_guard<std::mutex> guard(lock);
        played = playing;
        if (first_shown) {
          if (real_ns < 0) return kNever;
          when = real_ns + (pictures.front().pts_us - media_us) * 1000;
        }
      }
      if (when - now > kTwoRefreshes) return when - kTwoRefreshes;
      Picture p = std::move(pictures.front());
      pictures.pop_front();
      last_picture = p.pts_us;
      first_shown = true;
      if (now - when <= kTooLate) showing->show(std::move(p.data), p.format, when, {});
      if (played && !rendering_started) {
        rendering_started = true;
        emit(Event::kRenderingStart);
      }
    }
    return kNever;
  }

  // GenericSource::doSeek after the flush of both decoders.
  void begin_seek(const Seek& s) {
    int64_t time = s.time_us;
    if (video.in) {
      const auto mode = s.mode == 1   ? media::SeekMode::kNextSync
                        : s.mode == 2 ? media::SeekMode::kClosestSync
                                      : media::SeekMode::kPreviousSync;
      video.in->seek_to(time, mode);
      const media::Sample* sample = nullptr;
      if (s.mode != kSeekClosest && video.in->current(nullptr, &sample) == media::Extractor::Status::kOk) {
        time = std::max<int64_t>(0, sample->time_us);
      }
    }
    video.flush();
    pictures.clear();
    skip_until = s.mode == kSeekClosest ? s.time_us : -1;
    first_shown = false;
    last_picture = -1;
    if (sound.in) sound.in->seek_to(time, media::SeekMode::kClosestSync);
    sound.flush();
    pcm.clear();
    pcm_at = 0;
    fresh = true;
    std::lock_guard<std::mutex> guard(lock);
    sound_base = -1;
    if (track) {
      track->pause();
      track->flush();
    }
  }

  void change_output(std::shared_ptr<VideoOutput> next) {
    const bool had = showing != nullptr;
    showing = std::move(next);
    if (had && !showing) {  // FLUSH_CMD_SHUTDOWN
      video.flush();
      video.decoder.reset();
      pictures.clear();
      first_shown = false;
    } else if (!had && !fresh) {  // from the sync sample before the position
      std::lock_guard<std::mutex> guard(lock);
      if (!seek) ask_seek({now_us(), 0, false});
    }
  }

  // Both tracks are ready for the clock to start.
  bool primed() const {
    if (video_active() && !first_shown && !video.over) return false;
    if (!sound.usable()) return true;
    return audio::output_open() && (sound.over || (track && unplayed() >= track->params().sample_rate / 10));
  }

  bool sound_finished() const {
    return !sound.usable() || (sound.over && pcm_at >= pcm.size() &&
                               (unplayed() == 0 || track->state() == audio::Track::State::kStopped));
  }

  bool video_finished() const { return !video_active() || (video.over && pictures.empty() && now_us() >= last_picture); }

  void run() {
    std::unique_lock<std::mutex> guard(lock);
    while (!closed) {
      dirty = false;
      if (!started) {
        changed.wait(guard, [&] { return dirty || closed; });
        continue;
      }
      if (output != showing) {
        auto next = output;
        guard.unlock();
        change_output(std::move(next));
        guard.lock();
      }
      if (seek && !seek_begun) {
        seek_begun = true;
        const Seek s = *seek;
        guard.unlock();
        begin_seek(s);
        guard.lock();
      }
      guard.unlock();
      bool worked = feed_sound();
      worked = feed_video() || worked;
      int64_t next = show_pictures();
      guard.lock();
      if (closed) break;

      if (seek_begun && (!video_active() || first_shown || video.over)) {
        const bool notify = seek->notify;
        seek = std::exchange(queued, std::nullopt);
        seek_begun = false;
        if (notify) {
          guard.unlock();
          emit(Event::kSeekComplete);
          guard.lock();
        }
        continue;
      }
      if (seek || !playing) {
        // Nothing moves.
      } else if (!sound.usable() && !video_active()) {
        hold();
        playing = false;
      } else if (real_ns < 0) {
        if (primed()) {
          const bool heard = sound.usable() && unplayed() > 0;
          if (heard) media_us = sound_time();
          else if (fresh && last_picture >= 0) media_us = last_picture;
          real_ns = clock::monotonic_nanos();
          fresh = false;
          if (heard) track->start();
          guard.unlock();
          emit(Event::kStarted);
          guard.lock();
          continue;
        }
        next = clock::monotonic_nanos() + 10'000'000;
      } else {
        if (sound.usable() && track) {
          if (sound.over && pcm_at >= pcm.size() && track->state() == audio::Track::State::kPlaying) track->stop();
          if (unplayed() > 0 || !sound.over) {
            const int64_t heard = sound_time(), now = now_us();
            if (heard - now > kClockTolerance || now - heard > kClockTolerance) {
              media_us = heard;
              real_ns = clock::monotonic_nanos();
            }
          }
        }
        if (sound_finished() && video_finished()) {
          hold();
          if (looping) {
            ask_seek({0, 0, false});
          } else {
            playing = false;
            ended = true;
            guard.unlock();
            emit(Event::kComplete);
            guard.lock();
          }
          continue;
        }
        const int64_t now = clock::monotonic_nanos();
        next = std::min(next, now + 20'000'000);
        if (video_active() && video.over && pictures.empty()) {
          next = std::min(next, std::max(now + 1'000'000, real_ns + (last_picture - media_us) * 1000));
        }
      }
      if (worked) continue;
      const auto ready = [&] { return dirty || closed; };
      if (next == kNever) {
        changed.wait(guard, ready);
      } else if (const int64_t left = next - clock::monotonic_nanos(); left > 0) {
        changed.wait_for(guard, std::chrono::nanoseconds(left), ready);
      }
    }
    if (track) audio::release_track(track);
    track.reset();
  }
};

bool FilePlayer::takes(const media::Container& container) {
  return std::any_of(container.tracks.begin(), container.tracks.end(), is_video);
}

FilePlayer::FilePlayer(std::shared_ptr<media::ByteSource> source, media::Container container, Listener listener)
    : state_(std::make_shared<State>()) {
  State& s = *state_;
  s.listener = std::move(listener);
  s.duration = container.duration_us();
  for (media::Track& t : container.tracks) {
    if (!s.video.in && is_video(t)) s.video.in = alone(source, std::move(t));
    else if (!s.sound.in && t.audio) s.sound.in = alone(source, std::move(t));
  }
  if (s.sound.in) audio::open_output();
  std::thread([state = state_] { state->run(); }).detach();
}

FilePlayer::~FilePlayer() {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->hold();
  state_->closed = true;
  state_->changed.notify_all();
}

int64_t FilePlayer::duration_us() const { return state_->duration; }

void FilePlayer::video_size(int32_t& width, int32_t& height) const {
  display_size(state_->video.format(), nullptr, width, height);
}

int32_t FilePlayer::rotation() const { return int_of(state_->video.format(), "rotation-degrees"); }

void FilePlayer::set_output(std::shared_ptr<VideoOutput> output) {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->output = std::move(output);
  state_->wake();
}

void FilePlayer::set_looping(bool looping) {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->looping = looping;
}

void FilePlayer::set_volume(float left, float right) {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->volume[0] = left, state_->volume[1] = right;
  if (state_->track) state_->track->set_volume(left, right);
}

void FilePlayer::start() {
  std::lock_guard<std::mutex> guard(state_->lock);
  if (state_->ended) state_->ask_seek({0, 0, false});
  state_->ended = false;
  state_->started = state_->playing = true;
  state_->wake();
}

void FilePlayer::pause() {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->hold();
  state_->playing = false;
  state_->wake();
}

void FilePlayer::seek(int64_t time_us, int32_t mode, bool notify) {
  std::lock_guard<std::mutex> guard(state_->lock);
  state_->ended = false;
  state_->started = true;
  state_->ask_seek({time_us, mode, notify});
  state_->wake();
}

int64_t FilePlayer::position_us() const {
  std::lock_guard<std::mutex> guard(state_->lock);
  if (state_->seek) return state_->seek_position;
  return std::clamp<int64_t>(state_->now_us(), 0, state_->last_us());
}

}  // namespace aa::bridge
