// Opus for MediaCodec, MediaPlayer and SoundPool (framework-bridge/media_opus.h): C2SoftOpusDec's three
// headers, what it drops and the times it gives, on AOSP's libopus.
//
// Samples (tests/e2e/data/media), made once with FFmpeg 9.0.2 and libopus: sine440-opus.opus
// (test_media_ogg_wav.cpp), then
//   ffmpeg -f lavfi -i "sine=frequency=440:sample_rate=16000:duration=0.5" -ac 1 -c:a libopus
//          -application voip -b:a 12k -frame_duration 60 -bitexact sine440-opus-silk.opus
//   ffmpeg -f lavfi -i "aevalsrc=$E:s=48000:c=5.1:d=0.25" -c:a libopus -b:a 160k -bitexact
//          tones-opus-5.1.opus
// where $E is 4096*sin(2*PI*F*t)/32768 for F = 220, 330, 440, 550, 660 and 50, joined by "|": FFmpeg's
// order (FL FR FC LFE BL BR). ffprobe: 26 packets of 960 samples, 9 of 2880, 13 of 960; 312 to skip.
#include <random>

#include "framework-bridge/media_decoder.h"
#include "framework-bridge/media_opus.h"
#include "media_test.h"

using namespace media_test;
using bridge::media::kFlagCodecConfig;
using bridge::media::kFlagEndOfStream;

namespace {

Bytes le(uint64_t v, int bytes) {
  Bytes b;
  for (int i = 0; i < bytes; ++i) b.push_back(uint8_t(v >> (8 * i)));
  return b;
}
// An OpusHead; `mapping`: family 1, the streams, the coupled ones, the map.
Bytes head(int channels, int gain = 0, const Bytes& mapping = {}) {
  return ascii("OpusHead") + Bytes{1, uint8_t(channels)} + le(312, 2) + le(48000, 4) + le(uint16_t(gain), 2) + Bytes{uint8_t(!mapping.empty())} + mapping;
}
constexpr uint64_t kDelayNs = 6500000, kPrerollNs = 80000000;  // 312 and 3840 samples
Bytes part(const char* marker, const Bytes& body) { return ascii(marker) + le(body.size(), 8) + body; }

CodecConfig config(const Bytes& csd0 = {}, const Bytes& csd1 = {}, const Bytes& csd2 = {}) {
  CodecConfig c;
  c.mime = "audio/opus";
  c.sample_rate = 48000;
  c.channels = 1;
  c.csd0 = csd0, c.csd1 = csd1, c.csd2 = csd2;
  return c;
}
std::vector<Got> packets_of(const char* file) {
  auto x = open(read_file(file));
  if (!x || !x->select_track(0)) throw test::Failure("fichier refusé");
  return drain(*x);
}
Decoded decode(Decoder& decoder, const std::vector<Got>& packets) {
  Decoded d;
  std::deque<DecodedBuffer> out;
  for (const Got& p : packets) d.ok = d.ok && decoder.queue(p.bytes, p.time_us, 0, out, nullptr);
  d.ok = d.ok && decoder.queue({}, 0, kFlagEndOfStream, out, nullptr);
  take(out, d);
  return d;
}
double tone(const std::vector<int16_t>& pcm, int channels, int channel) {
  int crossings = 0, first = -1, last = 0;
  const int frames = int(pcm.size()) / channels;
  for (int i = 1201; i < frames - 1200; ++i) {
    if (pcm[size_t((i - 1) * channels + channel)] < 0 && pcm[size_t(i * channels + channel)] >= 0) {
      if (first < 0) first = i;
      else ++crossings;
      last = i;
    }
  }
  return crossings * 48000.0 / (last - first);
}

}  // namespace

TEST(media_opus_decode) {
  struct Case {
    const char* file;
    int channels, packets, samples;  // of a packet
    std::vector<double> tones;       // Vorbis's order: FL FC FR BL BR LFE
  };
  for (const Case& c : {Case{"sine440-opus.opus", 1, 26, 960, {440}}, Case{"sine440-opus-silk.opus", 1, 9, 2880, {440}},
                        Case{"tones-opus-5.1.opus", 6, 13, 960, {220, 440, 330, 660, 50, 550}}}) {
    const Decoded d = play_file(read_file(c.file));
    CHECK(d.ok && d.ended);
    CHECK_EQ(d.formats, 1);
    CHECK_EQ(d.rate, 48000);
    CHECK_EQ(d.channels, c.channels);
    CHECK_EQ(d.buffers, c.packets);
    // The 312 samples of the codec's delay are dropped; the end is not cut, as on a phone.
    CHECK_EQ(d.pcm.size(), size_t(c.packets * c.samples - 312) * size_t(c.channels));
    CHECK_EQ(d.times[0], int64_t(0));
    for (int i = 1; i < c.packets; ++i) CHECK_EQ(d.times[size_t(i)], (int64_t(c.samples) * i - 312) * 1000000 / 48000);
    for (int channel = 0; channel < c.channels; ++channel) {
      const double f = tone(d.pcm, c.channels, channel);
      std::printf("  %s, canal %d : %.1f Hz\n", c.file, channel, f);
      CHECK(std::fabs(f - c.tones[size_t(channel)]) < 3);
    }
    // What FFmpeg's libopus, in floating point, makes of the files: the same but for 2 units at most.
    if (c.channels == 1) {
      const Fit fit = fit_sine(d.pcm, 48000, 1, 0, 1200, 22800);
      std::printf("  amplitude %.1f, retard %.3f, reste %.4f\n", fit.amplitude, fit.late, fit.residue);
      const bool silk = c.samples == 2880;
      CHECK(std::fabs(fit.amplitude - (silk ? 4084.1 : 4086.9)) < 1);
      CHECK(std::fabs(fit.late - (silk ? -5.4 : -1.946)) < 0.05);
      CHECK(std::fabs(fit.residue - (silk ? 0.0071 : 0.0448)) < 0.001);
    }
  }
}

// The three headers, each in its buffer or all in one, given by the format or first in the stream.
TEST(media_opus_headers) {
  const auto packets = packets_of("sine440-opus.opus");
  const Bytes delay = le(kDelayNs, 8), preroll = le(kPrerollNs, 8);
  const Bytes unified = part("AOPUSHDR", head(1)) + part("AOPUSDLY", delay) + part("AOPUSPRL", preroll);
  auto decoder = Decoder::create(config(head(1), delay, preroll), nullptr);
  CHECK(decoder != nullptr);
  CHECK_EQ(decoder->initial_format().sample_rate, 48000);
  const Decoded whole = decode(*decoder, packets);
  CHECK(whole.ok);
  CHECK_EQ(whole.pcm.size(), size_t(26 * 960 - 312));
  const auto same = [&](const CodecConfig& c, const std::vector<Bytes>& first, uint32_t flags) {
    auto d = Decoder::create(c, nullptr);
    std::deque<DecodedBuffer> out;
    for (const Bytes& b : first) CHECK(d->queue(b, 0, flags, out, nullptr));
    CHECK(out.empty());
    CHECK(decode(*d, packets).pcm == whole.pcm);
  };
  same(config(), {head(1), delay, preroll}, kFlagCodecConfig);
  same(config(), {head(1), delay, preroll}, 0);
  same(config(unified), {}, 0);
  same(config(unified), {delay, preroll}, kFlagCodecConfig);  // the same again: ignored
  same(config(unified, delay, preroll), {}, 0);
  same(config(part("AOPUSPRL", preroll) + part("AOPUSDLY", delay) + part("AOPUSHDR", head(1))), {}, 0);
  same(config(head(1, 0, {1, 0, 0}), delay, preroll), {}, 0);
  same(config(head(1, 0, {1, 0, 255}), delay, preroll), {}, 0);  // the map of mono and stereo is not looked at
  // Three bytes nobody knows between two parts.
  same(config(part("AOPUSHDR", head(1)) + Bytes{1, 2, 3} + part("AOPUSDLY", delay) + part("AOPUSPRL", preroll)), {}, 0);

  // Without csd-1 and csd-2, the first two packets are taken for them, as on a phone.
  decoder = Decoder::create(config(head(1)), nullptr);
  std::deque<DecodedBuffer> out;
  CHECK(decoder->queue(packets[0].bytes, 0, 0, out, nullptr));
  CHECK(decoder->queue(packets[1].bytes, 0, 0, out, nullptr));
  CHECK(out.empty());
  std::string error;
  decoder = Decoder::create(config(head(1)), nullptr);
  CHECK(!decoder->queue(Bytes(7), 0, 0, out, &error));
  CHECK(!error.empty());

  // The gain, in 256ths of a dB: half of the sound at -6.02 dB.
  const Decoded quiet = decode(*Decoder::create(config(head(1, -1541), delay, preroll), nullptr), packets);
  const double loud = fit_sine(whole.pcm, 48000, 1, 0, 1200, 22800).amplitude;
  CHECK(std::fabs(fit_sine(quiet.pcm, 48000, 1, 0, 1200, 22800).amplitude / loud - 0.5) < 0.005);

  // The map of the channels: the first two exchanged, the last one silent.
  auto x = open(read_file("tones-opus-5.1.opus"));
  CodecConfig c = config_of(x->container().tracks[0].format);
  CHECK(x->select_track(0));
  CHECK(c.csd0 == head(6, 0, {4, 2, 0, 4, 1, 2, 3, 5}));
  const Decoded six = play(*x, *Decoder::create(c, nullptr));
  std::swap(c.csd0[21], c.csd0[22]);
  c.csd0[26] = 255;
  x->seek_to(0, SeekMode::kClosestSync);
  const Decoded mapped = play(*x, *Decoder::create(c, nullptr));
  CHECK_EQ(mapped.pcm.size(), six.pcm.size());
  for (size_t i = 0; i < six.pcm.size(); i += 6) {
    if (mapped.pcm[i] != six.pcm[i + 1] || mapped.pcm[i + 1] != six.pcm[i] || mapped.pcm[i + 3] != six.pcm[i + 3] || mapped.pcm[i + 5] != 0) {
      throw test::Failure("canaux mal rangés");
    }
  }

  // Broken ones, in the format or first in the stream.
  Bytes cut = unified;
  cut.pop_back();
  for (const Bytes& bad : std::vector<Bytes>{
           ascii("OpusHead"), Bytes(7), Bytes(40, 'x'), head(0), head(3), head(9, 0, Bytes(11)), head(255, 0, Bytes(257)), head(2, 0, {1, 1, 0}),
           head(2, 0, {1, 0, 0, 1}), head(2, 0, {0, 2, 0, 1}), head(3, 0, {2, 1, 0, 1, 3}), head(3, 0, {2, 1, 0, 1}), head(1) + Bytes(258), cut,
           part("AOPUSHDR", head(1)), part("AOPUSDLY", delay) + part("AOPUSPRL", preroll) + part("AOPUSPRL", preroll) + Bytes(40),
           ascii("AOPUSHDR") + le(UINT64_MAX, 8) + Bytes(100), ascii("AOPUSDLY") + le(9, 8) + Bytes(100), part("AOPUSHDR", head(1)) + ascii("AOPUSPRL") + Bytes(60)}) {
    auto d = Decoder::create(config(bad), nullptr);
    CHECK(d != nullptr);
    CHECK(!d->queue(packets[0].bytes, 0, 0, out, &error));
    d->flush();
    CHECK(!d->queue(packets[0].bytes, 0, 0, out, &error));  // for good
    CHECK(!Decoder::create(config(), nullptr)->queue(bad, 0, kFlagCodecConfig, out, &error));
  }
}

// What a seek leads to: the pre-roll dropped behind a flush, the delay at time 0.
TEST(media_opus_seek) {
  auto x = open(read_file("sine440-opus.opus"));
  CHECK(x->select_track(0));
  auto decoder = Decoder::create(config_of(x->container().tracks[0].format), nullptr);
  const Decoded whole = play(*x, *decoder);
  for (SeekMode mode : {SeekMode::kPreviousSync, SeekMode::kNextSync, SeekMode::kClosestSync}) {
    decoder->flush();
    CHECK_EQ(seek(*x, 250000, mode), int64_t(93500));  // the packet of sample 4488
    const Decoded rest = play(*x, *decoder);
    // Four packets are dropped, and what is left bears the time of the first of them.
    CHECK_EQ(rest.pcm.size(), whole.pcm.size() - 4488 - 3840);
    CHECK_EQ(rest.times[0], int64_t(93500));
    CHECK_EQ(rest.times[1], int64_t(93500 + 20000));
    CHECK_EQ(rest.formats, 0);
    // A pure sine is predicted from what came before: 80 ms do not make up for it. FFmpeg's libopus,
    // started at that packet, is as far from the whole sound: 2019 at most in the fifth packet, 1 from
    // the fourteenth on.
    const auto apart = [&](size_t from, size_t to) {
      int most = 0;
      for (size_t i = from; i < to; ++i) most = std::max(most, std::abs(rest.pcm[i] - whole.pcm[4488 + 3840 + i]));
      return most;
    };
    CHECK(std::abs(apart(0, 960) - 2019) < 10);
    CHECK(apart(9 * 960, rest.pcm.size()) < 5);
  }
  decoder->flush();
  CHECK_EQ(seek(*x, 0, SeekMode::kClosestSync), int64_t(0));
  CHECK(play(*x, *decoder).pcm == whole.pcm);
  // A delay longer than the sound, or out of all proportion: nothing comes out.
  for (uint64_t ns : {uint64_t(1000000000), uint64_t(INT64_MAX), UINT64_MAX}) {
    const Decoded none = decode(*Decoder::create(config(head(1), le(ns, 8), le(ns, 8)), nullptr), packets_of("sine440-opus.opus"));
    CHECK(none.ok && none.ended);
    CHECK(none.pcm.empty());
    CHECK_EQ(none.formats, 0);
  }
}

// Bytes at random: an error or some sound.
TEST(media_opus_hostile) {
  const auto start = std::chrono::steady_clock::now();
  std::mt19937 random(440);
  const auto mono = packets_of("sine440-opus.opus"), silk = packets_of("sine440-opus-silk.opus"), six = packets_of("tones-opus-5.1.opus");
  const Bytes delay = le(kDelayNs, 8), preroll = le(kPrerollNs, 8);
  const Bytes unified = part("AOPUSHDR", head(6, 0, {4, 2, 0, 4, 1, 2, 3, 5})) + part("AOPUSDLY", delay) + part("AOPUSPRL", preroll);
  size_t decoded = 0, refused = 0;
  for (int round = 0; round < 4000; ++round) {
    const auto& from = round % 3 == 0 ? mono : round % 3 == 1 ? silk : six;
    auto decoder = Decoder::create(config(round % 3 == 2 ? unified : head(1 + round % 2), delay, preroll), nullptr);
    std::deque<DecodedBuffer> out;
    for (size_t i = 0; i < 4; ++i) {
      Bytes b = from[random() % from.size()].bytes;
      if (round % 5 == 0) b.assign(1 + random() % 300, 0);
      if (round % 5 != 1) for (size_t k = 0; k < b.size(); k += 1 + random() % 40) b[k] = uint8_t(random());
      if (random() % 4 == 0) b.resize(1 + random() % b.size());
      if (!decoder->queue(b, int64_t(random()) << 31, 0, out, nullptr)) {
        ++refused;
        break;
      }
    }
    for (const DecodedBuffer& b : out) {
      CHECK(b.data.size() <= size_t(5760 * 2 * (round % 3 == 2 ? 6 : 2)));
      decoded += b.data.size();
    }
    // The headers too.
    Bytes csd = round % 2 ? unified : head(1 + int(random() % 9), int(random()), {uint8_t(random() % 9), uint8_t(random() % 5), 0, 1, 2, 3, 4, 5, 6, 7});
    for (int i = 0; i < 1 + round % 4; ++i) csd[8 + random() % (csd.size() - 8)] = uint8_t(random());
    if (round % 7 == 0) csd.resize(random() % csd.size());
    decoder = Decoder::create(config(csd, delay, preroll), nullptr);
    for (int i = 0; i < 2; ++i) decoder->queue(from[size_t(i)].bytes, 0, 0, out, nullptr);
  }
  // One stream whose packets say 120 ms in a byte.
  auto decoder = Decoder::create(config(head(1), delay, preroll), nullptr);
  std::deque<DecodedBuffer> out;
  CHECK(decoder->queue(Bytes{3 << 3 | 3, 2}, 0, 0, out, nullptr));
  CHECK_EQ(out.back().data.size(), size_t(5760 - 312) * 2);
  CHECK(!decoder->queue(Bytes{3 << 3 | 3, 3}, 1, 0, out, nullptr));  // 180
  std::printf("  %zu octets décodés, %zu flux refusés, %lld ms\n", decoded, refused, static_cast<long long>(ms_since(start)));
  CHECK(refused > 500 && decoded > 1000000);
  CHECK(ms_since(start) < 30000);
}

// What MediaPlayer and SoundPool play, and libmediandk.
TEST(media_opus_player) {
  bridge::media::DecodedAudio sound;
  std::string error;
  for (const char* file : {"sine440-opus.opus", "sine440-opus-silk.opus", "tones-opus-5.1.opus"}) {
    CHECK(bridge::media::decode(read_file(file), sound, &error));
    const Decoded d = play_file(read_file(file));
    CHECK(sound.pcm == d.pcm);
    CHECK_EQ(int32_t(sound.channels), d.channels);
    CHECK_EQ(sound.sample_rate, 48000u);
    CHECK_EQ(sound.mime, std::string("audio/opus"));
    CHECK_EQ(sound.duration_us.value_or(-1), int64_t(file[0] == 't' ? 250000 : 500000));
  }
  const Bytes file = read_file("sine440-opus.opus");
  for (size_t size = 0; size < file.size(); size += 50) bridge::media::decode(Bytes(file.begin(), file.begin() + long(size)), sound, &error);
  NdkProcess process;
  process.write("sine440-opus.opus", file);
  const Decoded d = ndk_play("sine440-opus.opus");
  CHECK(d.ended);
  CHECK_EQ(d.rate, 48000);
  CHECK(d.pcm == play_file(file).pcm);
}
