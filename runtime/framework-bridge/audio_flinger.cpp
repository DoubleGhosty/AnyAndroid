// The primary output and its tracks: see audio_flinger.h.
#include "framework-bridge/audio_flinger.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>

#include <windows.h>
#include <mmsystem.h>

namespace aa::bridge::audio {

size_t bytes_per_sample(Format f) {
  switch (f) {
    case Format::kPcm8:
      return 1;
    case Format::kPcm16:
      return 2;
    case Format::kPcm24:
      return 3;
    case Format::kPcm32:
    case Format::kFloat:
      return 4;
  }
  return 2;
}

namespace {

// How much of each channel goes to each side.
struct Gains {
  float side[kMaxChannels][2] = {};
};

// The usual places of a number of channels (audio_channel_out_mask_from_count).
uint32_t mask_of_count(uint32_t channels) {
  switch (channels) {
    case 3:
      return 0x7;  // front left, right, centre
    case 4:
      return 0x33;  // front and back pairs
    case 5:
      return 0x37;
    case 6:
      return 0x3F;  // 5.1
    case 7:
      return 0x13F;  // 5.1 and back centre
    case 8:
      return 0x63F;  // 7.1
    default:
      return kIndexMask | (channels >= 31 ? 0x7FFFFFFFu : (1u << channels) - 1);
  }
}

Gains gains_of(const TrackParams& p) {
  constexpr float kHalfPower = 0.70710678f;
  Gains g;
  const uint32_t mask = p.channel_mask ? p.channel_mask : mask_of_count(p.channels);
  uint32_t channel = 0;
  for (uint32_t bit = 0; bit < 31 && channel < std::min(p.channels, kMaxChannels); bit++) {
    if (!(mask & (1u << bit))) continue;
    float* side = g.side[channel++];
    if (mask & kIndexMask) {
      if (bit < 2) side[bit] = 1;
      continue;
    }
    switch (1u << bit) {
      case 0x1:   // front left
      case 0x40:  // front left of centre
        side[0] = 1;
        break;
      case 0x2:  // the same, right
      case 0x80:
        side[1] = 1;
        break;
      case 0x10:     // back left
      case 0x200:    // side left
      case 0x1000:   // top front left
      case 0x8000:   // top back left
      case 0x40000:  // top side left
        side[0] = kHalfPower;
        break;
      case 0x20:  // the same, right
      case 0x400:
      case 0x4000:
      case 0x20000:
      case 0x80000:
        side[1] = kHalfPower;
        break;
      case 0x8:  // low frequencies
        side[0] = side[1] = 0.5f;
        break;
      default:  // centres
        side[0] = side[1] = kHalfPower;
        break;
    }
  }
  return g;
}

}  // namespace

struct Track::Impl {
  mutable std::mutex lock;
  TrackParams p;
  size_t frame_size = 0;
  std::vector<uint8_t> buffer;  // frame_count frames
  // Stream tracks: frames written and consumed since creation or the last flush (the ring's
  // write and read counters). Static tracks: `written` is the number of valid frames, `cursor`
  // the next frame to play.
  uint64_t written = 0, consumed = 0;
  size_t cursor = 0;
  double frac = 0;  // resampler phase between the current source frame and the next
  State state = State::kStopped;
  float volume[2] = {1, 1};
  uint32_t position = 0;  // frames consumed, the playback head
  uint32_t marker = 0;
  bool marker_reached = false;
  uint32_t period = 0, next_period = 0;
  uint32_t loop_start = 0, loop_end = 0;
  int32_t loop_count = 0;
  bool end_reported = false;
  uint32_t underruns = 0;
  uint32_t underrun_events = 0;
  bool underrunning = false;
  size_t buffer_size = 0;  // of frame_count, what write() may fill
  size_t notify_free = 0;
  bool mixed_down = false;  // `gains` apply: more than two channels, or channels without a place
  Gains gains;
  std::chrono::steady_clock::time_point moved{};  // when the head last moved
  std::vector<TrackEvent> events;
  std::function<void()> listener;
  // The e2e summary of what this track rendered.
  int number = 0;  // in creation order
  uint64_t rendered = 0, read = 0;
  int32_t peak = 0;
  uint64_t checksum = 1469598103934665603ull;  // FNV-1a
  bool capture = false;
  std::vector<int16_t> captured;

  // Source frame k frames after the read point, as float samples; false when there is none.
  bool frame(size_t k, float* out) const {
    size_t index;
    if (p.is_static) {
      size_t at = cursor + k;
      if (at >= written) return false;
      index = at;
    } else {
      if (consumed + k >= written) return false;
      index = size_t((consumed + k) % p.frame_count);
    }
    const uint8_t* f = buffer.data() + index * frame_size;
    if (mixed_down) {
      float in[kMaxChannels];
      samples(f, in);
      out[0] = out[1] = 0;
      for (uint32_t c = 0; c < p.channels; c++) {
        for (int side = 0; side < 2; side++) out[side] += in[c] * gains.side[c][side];
      }
      return true;
    }
    samples(f, out);
    if (p.channels == 1) out[1] = out[0];
    return true;
  }

  // The samples of the frame at `f`, one per channel.
  void samples(const uint8_t* f, float* out) const {
    for (uint32_t c = 0; c < p.channels; c++) {
      switch (p.format) {
        case Format::kPcm8:
          out[c] = (float(f[c]) - 128.0f) / 128.0f;
          break;
        case Format::kPcm16: {
          int16_t s;
          std::memcpy(&s, f + c * 2, 2);
          out[c] = float(s) / 32768.0f;
          break;
        }
        case Format::kPcm24: {
          const uint8_t* b = f + c * 3;
          const int32_t s = int32_t(uint32_t(b[0]) << 8 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 24) >> 8;
          out[c] = float(s) / 8388608.0f;
          break;
        }
        case Format::kPcm32: {
          int32_t s;
          std::memcpy(&s, f + c * 4, 4);
          out[c] = float(double(s) / 2147483648.0);
          break;
        }
        case Format::kFloat:
          std::memcpy(&out[c], f + c * 4, 4);
          break;
      }
    }
  }

  // Frames write() may still take (stream tracks).
  size_t room() const {
    const size_t queued = size_t(written - consumed);
    return buffer_size > queued ? buffer_size - queued : 0;
  }

  // One source frame is consumed: the read point moves, the head advances, loops apply.
  void advance() {
    position++;
    read++;
    if (p.is_static) {
      cursor++;
      if (loop_count != 0 && loop_end > loop_start && cursor >= loop_end) {
        cursor = loop_start;
        if (loop_count > 0) loop_count--;
      }
    } else {
      consumed++;
    }
  }

  // Renders up to `frames` output frames into out (stereo, added); returns how many.
  uint32_t render(float* out, uint32_t frames) {
    const double step = double(p.sample_rate) / double(kOutputSampleRate);
    uint32_t n = 0;
    float a[2], b[2];
    while (n < frames) {
      // The source frames the phase went past are consumed (each existed when it was used).
      while (frac >= 1.0 && frame(0, a)) {
        frac -= 1.0;
        advance();
      }
      if (frac >= 1.0 || !frame(0, a)) break;
      if (!frame(1, b)) {
        b[0] = a[0];
        b[1] = a[1];
      }
      float l = float(a[0] + (b[0] - a[0]) * frac) * volume[0];
      float r = float(a[1] + (b[1] - a[1]) * frac) * volume[1];
      out[n * 2] += l;
      out[n * 2 + 1] += r;
      for (float v : {l, r}) {
        int32_t s = int32_t(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
        peak = std::max(peak, std::abs(s));
        if (capture) captured.push_back(int16_t(s));
        uint16_t u = uint16_t(int16_t(s));
        for (int byte = 0; byte < 2; byte++) {
          checksum ^= (u >> (8 * byte)) & 0xff;
          checksum *= 1099511628211ull;
        }
      }
      n++;
      frac += step;
    }
    // The frames the phase passed at the end are consumed now, so that the head counts them.
    while (frac >= 1.0 && frame(0, a)) {
      frac -= 1.0;
      advance();
    }
    rendered += n;
    return n;
  }

  // The marker and periodic position events the head crossed.
  bool post_position_events() {
    bool any = false;
    if (marker > 0 && !marker_reached && position >= marker) {
      marker_reached = true;
      events.push_back({TrackEvent::Kind::kMarker, marker});
      any = true;
    }
    while (period > 0 && position >= next_period) {
      events.push_back({TrackEvent::Kind::kNewPosition, next_period});
      next_period += period;
      any = true;
    }
    return any;
  }
};

namespace {

struct Output {
  std::mutex lock;
  std::vector<std::shared_ptr<Track::Impl>> active;
  std::vector<std::shared_ptr<Track::Impl>> all;  // for the summary, in creation order
  bool started = false;
  bool summary = false;
  bool capture = false;
  int created = 0;
  std::atomic<bool> opened{false};  // the device, or known to be none
};

// The host's device, the mixer thread's own.
struct Device {
  HWAVEOUT out = nullptr;
  std::vector<WAVEHDR> headers;
  std::vector<std::vector<int16_t>> blocks;
};

Output& output() {
  static auto* o = new Output();  // never destroyed: the mixer thread outlives main
  return *o;
}

// waveOut on the default device, 48000 Hz stereo 16-bit; none when the host has no device.
void open_device(Device& d) {
  WAVEFORMATEX fmt{};
  fmt.wFormatTag = WAVE_FORMAT_PCM;
  fmt.nChannels = kOutputChannels;
  fmt.nSamplesPerSec = kOutputSampleRate;
  fmt.wBitsPerSample = 16;
  fmt.nBlockAlign = fmt.nChannels * fmt.wBitsPerSample / 8;
  fmt.nAvgBytesPerSec = fmt.nSamplesPerSec * fmt.nBlockAlign;
  if (waveOutOpen(&d.out, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
    d.out = nullptr;
    return;
  }
  constexpr size_t kBlocks = 8;
  d.headers.assign(kBlocks, WAVEHDR{});
  d.blocks.assign(kBlocks, std::vector<int16_t>(kPeriodFrames * kOutputChannels));
}

void play(Device& d, const float* mix) {
  if (!d.out) return;
  for (size_t i = 0; i < d.headers.size(); i++) {
    WAVEHDR& h = d.headers[i];
    if ((h.dwFlags & WHDR_PREPARED) && !(h.dwFlags & WHDR_DONE)) continue;  // still queued
    if (h.dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(d.out, &h, sizeof h);
    auto& block = d.blocks[i];
    for (size_t s = 0; s < block.size(); s++) {
      block[s] = int16_t(std::lround(std::clamp(mix[s], -1.0f, 1.0f) * 32767.0f));
    }
    h = WAVEHDR{};
    h.lpData = reinterpret_cast<LPSTR>(block.data());
    h.dwBufferLength = DWORD(block.size() * sizeof(int16_t));
    waveOutPrepareHeader(d.out, &h, sizeof h);
    waveOutWrite(d.out, &h, sizeof h);
    return;
  }
  // Every block still queued: the device is behind, this period is dropped.
}

// AudioFlinger::MixerThread::threadLoop: one period every 10 ms.
void mixer_loop() {
  Output& o = output();
  Device device;
  auto next = std::chrono::steady_clock::now();
  std::vector<float> mix(kPeriodFrames * kOutputChannels);
  std::vector<float> part(kPeriodFrames * kOutputChannels);
  while (true) {
    next += std::chrono::milliseconds(10);
    std::this_thread::sleep_until(next);
    std::vector<std::shared_ptr<Track::Impl>> tracks;
    bool summary;
    {
      std::lock_guard<std::mutex> guard(o.lock);
      tracks = o.active;
      summary = o.summary;
    }
    // Windows takes a quarter of a second to open its device: before any frame is mixed, or the first
    // ones would wait for it, then come all at once and be dropped.
    if (!summary && !o.opened) {
      open_device(device);
      o.opened = true;
      next = std::chrono::steady_clock::now();
      continue;
    }
    std::fill(mix.begin(), mix.end(), 0.0f);
    bool audible = false;
    for (auto& t : tracks) {
      std::function<void()> notify;
      {
        std::lock_guard<std::mutex> guard(t->lock);
        if (t->state != Track::State::kPlaying && t->state != Track::State::kStopping) continue;
        std::fill(part.begin(), part.end(), 0.0f);
        const uint32_t head = t->position;
        uint32_t n = t->render(part.data(), kPeriodFrames);
        if (t->position != head) t->moved = std::chrono::steady_clock::now();
        if (n > 0) audible = true;
        for (size_t s = 0; s < size_t(n) * kOutputChannels; s++) mix[s] += part[s];
        if (n < kPeriodFrames) {
          if (t->p.is_static) {
            if (!t->end_reported && t->cursor >= t->written) {
              t->end_reported = true;
              t->events.push_back({TrackEvent::Kind::kBufferEnd, t->position});
            }
          } else if (t->state == Track::State::kStopping) {
            t->state = Track::State::kStopped;  // drained
          } else if (t->written > 0) {
            t->underruns++;
            if (!t->underrunning) t->underrun_events++;
            t->underrunning = true;
          }
        } else {
          t->underrunning = false;
        }
        bool wake = t->post_position_events() || !t->events.empty();
        if (t->notify_free > 0 && t->room() >= t->notify_free) wake = true;
        if (wake && t->listener) notify = t->listener;
      }
      if (notify) notify();
    }
    if (audible && !summary) play(device, mix.data());
  }
}

void ensure_mixer_locked(Output& o) {
  if (o.started) return;
  o.started = true;
  std::thread(mixer_loop).detach();
}

}  // namespace

Track::Track(const TrackParams& params) : params_(params), impl_(std::make_shared<Impl>()) {
  impl_->p = params;
  impl_->buffer_size = params.frame_count;
  impl_->mixed_down = params.channels > 2 || (params.channel_mask & kIndexMask);
  if (impl_->mixed_down) impl_->gains = gains_of(params);
  impl_->frame_size = frame_size();
  impl_->buffer.assign(params.frame_count * impl_->frame_size, 0);
}

size_t Track::write(const uint8_t* data, size_t bytes) {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  size_t fs = t.frame_size;
  if (t.p.is_static) {
    size_t n = std::min(bytes, t.buffer.size());
    std::memcpy(t.buffer.data(), data, n);
    t.written = std::max<uint64_t>(t.written, n / fs);
    t.end_reported = false;
    return n;
  }
  size_t frames = std::min(t.room(), bytes / fs);
  for (size_t i = 0; i < frames; i++) {
    size_t index = size_t((t.written + i) % t.p.frame_count);
    std::memcpy(t.buffer.data() + index * fs, data + i * fs, fs);
  }
  t.written += frames;
  return frames * fs;
}

void Track::start() {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  t.state = State::kPlaying;
}

void Track::stop() {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  if (t.p.is_static) {
    // AudioTrack::stop of a static track: back to the start of the buffer.
    t.state = State::kStopped;
    t.cursor = 0;
    t.frac = 0;
    return;
  }
  if (t.state == State::kPlaying) {
    t.state = t.written > t.consumed ? State::kStopping : State::kStopped;
  } else if (t.state == State::kPaused) {
    t.state = State::kStopped;
  }
}

void Track::pause() {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  if (t.state == State::kPlaying || t.state == State::kStopping) t.state = State::kPaused;
}

void Track::flush(bool while_stopping) {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  if (t.p.is_static || t.state == State::kPlaying || (t.state == State::kStopping && !while_stopping)) return;
  // AudioFlinger::Track::flush: what was not played is dropped; the head goes back to 0.
  t.written = t.consumed = 0;
  t.position = 0;
  t.frac = 0;
  t.next_period = t.period;
  t.marker_reached = false;
  t.state = State::kFlushed;
}

Track::State Track::state() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->state;
}

uint32_t Track::position() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->position;
}

uint64_t Track::written_frames() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->written;
}

bool Track::reload_static() {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  if (!t.p.is_static) return false;
  t.cursor = 0;
  t.frac = 0;
  t.position = 0;
  t.marker_reached = false;
  t.next_period = t.period;
  t.end_reported = false;
  return true;
}

bool Track::set_position(uint32_t frame) {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  if (!t.p.is_static || t.state == State::kPlaying || frame > t.written) return false;
  t.cursor = frame;
  t.frac = 0;
  t.end_reported = false;
  return true;
}

bool Track::seek(uint32_t frame) {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  if (!t.p.is_static) return false;
  t.cursor = std::min<size_t>(frame, t.written);
  t.frac = 0;
  t.end_reported = false;
  return true;
}

uint32_t Track::cursor() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return uint32_t(impl_->p.is_static ? impl_->cursor : impl_->consumed);
}

int32_t new_unique_id(int use) {
  static std::atomic<int32_t> next[8] = {8, 8, 8, 8, 8, 8, 8, 8};
  return next[use & 7].fetch_add(8) | (use & 7);
}

bool Track::set_loop(uint32_t start, uint32_t end, int32_t count) {
  Impl& t = *impl_;
  std::lock_guard<std::mutex> guard(t.lock);
  if (!t.p.is_static) return false;
  t.loop_start = start;
  t.loop_end = end;
  t.loop_count = count;
  return true;
}

void Track::set_sample_rate(uint32_t rate) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  if (rate > 0) impl_->p.sample_rate = rate;
}

void Track::set_volume(float left, float right) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->volume[0] = left;
  impl_->volume[1] = right;
}

void Track::set_marker(uint32_t frame) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->marker = frame;
  impl_->marker_reached = false;
}

uint32_t Track::marker() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->marker;
}

void Track::set_update_period(uint32_t frames) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->period = frames;
  impl_->next_period = impl_->position + frames;
}

uint32_t Track::update_period() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->period;
}

uint32_t Track::underruns() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->underruns;
}

uint32_t Track::underrun_events() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->underrun_events;
}

size_t Track::free_frames() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  if (impl_->p.is_static) return 0;
  return impl_->room();
}

void Track::set_buffer_size(size_t frames) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->buffer_size = std::min(frames, impl_->p.frame_count);
}

size_t Track::buffer_size() const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  return impl_->buffer_size;
}

void Track::set_notify_free(size_t frames) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->notify_free = frames;
}

bool Track::timestamp(uint32_t& position, std::chrono::steady_clock::time_point& when) const {
  std::lock_guard<std::mutex> guard(impl_->lock);
  position = impl_->position;
  when = impl_->moved;
  return impl_->moved != std::chrono::steady_clock::time_point{};
}

std::vector<TrackEvent> Track::take_events() {
  std::lock_guard<std::mutex> guard(impl_->lock);
  std::vector<TrackEvent> out;
  out.swap(impl_->events);
  return out;
}

void Track::set_event_listener(std::function<void()> listener) {
  std::lock_guard<std::mutex> guard(impl_->lock);
  impl_->listener = std::move(listener);
}

std::shared_ptr<Track> create_track(const TrackParams& params) {
  auto track = std::make_shared<Track>(params);
  Output& o = output();
  std::lock_guard<std::mutex> guard(o.lock);
  track->impl()->number = ++o.created;
  track->impl()->capture = o.summary && o.capture;
  o.all.push_back(track->impl());
  o.active.push_back(track->impl());
  ensure_mixer_locked(o);
  return track;
}

void open_output() {
  Output& o = output();
  std::lock_guard<std::mutex> guard(o.lock);
  ensure_mixer_locked(o);
}

bool output_open() {
  Output& o = output();
  std::lock_guard<std::mutex> guard(o.lock);
  return o.summary || o.opened;
}

void release_track(const std::shared_ptr<Track>& track) {
  if (!track) return;
  {
    std::lock_guard<std::mutex> guard(track->impl()->lock);
    track->impl()->state = Track::State::kStopped;
    track->impl()->listener = nullptr;
  }
  Output& o = output();
  std::lock_guard<std::mutex> guard(o.lock);
  auto& a = o.active;
  a.erase(std::remove(a.begin(), a.end(), track->impl()), a.end());
  // Kept for the summary only: a game opens and closes tracks for as long as it runs.
  if (!o.summary) o.all.erase(std::remove(o.all.begin(), o.all.end(), track->impl()), o.all.end());
}

void configure_output(const OutputOptions& options) {
  Output& o = output();
  std::lock_guard<std::mutex> guard(o.lock);
  o.summary = options.summary;
  o.capture = options.capture;
}

int track_count() {
  Output& o = output();
  std::lock_guard<std::mutex> guard(o.lock);
  return o.created;
}

std::vector<int16_t> captured_samples(int number) {
  Output& o = output();
  std::lock_guard<std::mutex> guard(o.lock);
  for (const auto& t : o.all) {
    if (t->number != number) continue;
    std::lock_guard<std::mutex> tg(t->lock);
    return t->captured;
  }
  return {};
}

std::vector<std::string> output_summary() {
  Output& o = output();
  std::lock_guard<std::mutex> guard(o.lock);
  std::vector<std::string> lines;
  if (!o.summary) return lines;
  for (const auto& t : o.all) {
    std::lock_guard<std::mutex> tg(t->lock);
    const std::string channels = t->p.channels == 1   ? "mono"
                                 : t->p.channels == 2 ? "stéréo"
                                                      : std::to_string(t->p.channels) + " canaux";
    char line[256];
    std::snprintf(line, sizeof line,
                  "sortie audio : piste %d : %u Hz %s, %llu trames lues, %llu trames rendues, crête %d, "
                  "somme %016llx",
                  t->number, t->p.sample_rate, channels.c_str(),
                  static_cast<unsigned long long>(t->read), static_cast<unsigned long long>(t->rendered),
                  t->peak, static_cast<unsigned long long>(t->checksum));
    lines.push_back(line);
  }
  return lines;
}

}  // namespace aa::bridge::audio
