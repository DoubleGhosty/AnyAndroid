// MediaMetadataRetriever's bridge side (framework-bridge/media_retriever.h): the tags of MP3 and MP4 files, their
// encoding, and the pictures of a video.
//
// Samples (tests/e2e/data/media):
// - numbered-tags.mp4, made once with FFmpeg 9.0.2: twenty pictures of 96x64 at 10 a second, two groups of ten with
//   B pictures, pixels of 4:3, turned by 90 degrees. The left half's luma is 40 + 8 times the picture's number; the
//   right half is light at the top, dark at the bottom, with a grain from the tenth on (its sync sample is larger).
//     ffmpeg -f lavfi -i "color=c=black:s=96x64:r=10:d=2,format=yuv420p,geq=lum='if(lt(X,48),40+8*N,if(lt(Y,32),200,
//              60+if(gte(N,10),40*mod(floor(X/2)*7+floor(Y/2)*13,5)/4,0)))':cb=128:cr=128,setsar=4/3"
//            -f lavfi -i "aevalsrc=0.125*sin(880*PI*t):s=48000:d=2" -c:v libx264 -crf 12 -g 10 -keyint_min 10
//            -sc_threshold 0 -bf 2 -preset slow -c:a aac -b:a 32k -bitexact v.mp4
//     ffmpeg -display_rotation:v 270 -i v.mp4 -i cover.png -map 0:v -map 0:a -map 1 -c copy -disposition:v:1
//            attached_pic -metadata title=... -metadata creation_time=2026-12-28T06:30:00Z -fflags +bitexact
// - cyrillic-tags.mp3: sine440-cbr48.mp3 behind an ID3v2.3 tag whose texts are in Windows-1251, said to be ISO-8859-1
//   as taggers of old did, with the same cover (a PNG of 8x8).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "framework-bridge/media_id3.h"
#include "framework-bridge/media_mp4_tags.h"
#include "framework-bridge/media_retriever.h"
#include "framework-bridge/media_tag_encoding.h"
#include "media_test.h"

using namespace media_test;
using bridge::media::Id3;
using bridge::media::Mp4Tags;
using bridge::media::Retriever;
using bridge::media::Tags;
using bridge::media::VideoFrame;

namespace {

std::unique_ptr<Retriever> retriever(Bytes file) {
  std::string error;
  auto r = Retriever::open(std::make_shared<MemorySource>(std::move(file)), &error);
  if (!r) std::printf("  %s\n", error.c_str());
  return r;
}

// "clé=valeur" of every key that has one.
std::string all_of(Retriever& r) {
  std::string out;
  for (int32_t key = 0; key <= 45; ++key) {
    if (const std::string* v = r.metadata(key)) out += (out.empty() ? "" : "|") + std::to_string(key) + "=" + *v;
  }
  return out;
}

bool skip_without_avc() {
  std::string why;
  if (bridge::media::decoder_available("video/avc", &why)) return false;
  std::printf("  [SKIP] %s\n", why.c_str());
  return true;
}

constexpr int kNoPicture = -1;
// The number of a picture of numbered-tags.mp4, by the grey of its left half (limited range).
int number_of(const VideoFrame& f, int x, int y) {
  const int grey = int(f.pixels[size_t(y * f.width + x)] >> 8 & 0xff);
  return int(std::lround((grey * 219.0 / 255 + 16 - 40) / 8));
}
int at_time(Retriever& r, int64_t time_us, int32_t option) {
  VideoFrame f;
  std::string why;
  return r.frame_at_time(time_us, option, f, &why) ? number_of(f, 20, 40) : kNoPicture;
}
int at_index(Retriever& r, int32_t index) {
  VideoFrame f;
  std::string why;
  return r.frame_at_index(index, f, &why) ? number_of(f, 20, 40) : kNoPicture;
}

// --- ID3 ------------------------------------------------------------------------------------------

Bytes syncsafe(size_t n) { return {uint8_t(n >> 21 & 0x7f), uint8_t(n >> 14 & 0x7f), uint8_t(n >> 7 & 0x7f), uint8_t(n & 0x7f)}; }
Bytes tag(int version, uint8_t flags, const Bytes& frames) {
  return ascii("ID3") + Bytes{uint8_t(version), 0, flags} + syncsafe(frames.size()) + frames;
}
Bytes frame(int version, const char* id, const Bytes& body, uint16_t flags = 0) {
  if (version == 2) return ascii(id) + be(body.size(), 3) + body;
  return ascii(id) + (version == 4 ? syncsafe(body.size()) : be(body.size(), 4)) + be(flags, 2) + body;
}
Format id3_metadata(const Bytes& file, bool ignore_v1 = false) {
  Format f;
  MemorySource source(file);
  Id3 tags;
  if (tags.parse(source, ignore_v1)) add_id3_metadata(tags, f, false);
  return f;
}

}  // namespace

TEST(media_retriever_mp4_metadata) {
  Bytes file = read_file("numbered-tags.mp4");
  // FFmpeg says where it was in 3GPP's 'loci', which Android does not read; in the box of telephones, it is told.
  CHECK(retriever(file)->metadata(23) == nullptr);
  const size_t place = find_box(file, "loci");
  const Bytes where = ascii("\251xyz") + be(18, 2) + be(0x15c7, 2) + ascii("+48.8577+002.2950/");
  std::copy(where.begin(), where.end(), file.begin() + long(place) + 4);
  auto r = retriever(file);
  CHECK(r != nullptr);
  const int64_t bitrate = int64_t(double(file.size()) * 8e6 / 2'000'000);
  CHECK_EQ(all_of(*r), "0=3/7|1=Vidéos d'essai|2=AnyAndroid|5=20261228T063000.000Z|6=Test|7=Vingt images|8=2026|9=2000|10=2|"
                       "12=video/mp4|16=yes|17=yes|18=96|19=64|20=" + std::to_string(bitrate) +
                       "|23=+48.8577+002.2950/|24=90|32=20|38=48000|40=video/avc");
  const Bytes* cover = r->album_art();
  CHECK(cover != nullptr);
  CHECK_EQ(cover->size(), size_t(98));
  CHECK(std::equal(cover->begin() + 1, cover->begin() + 4, "PNG"));

  auto plain = retriever(read_file("testsrc2-sine440.mkv"));
  CHECK(plain != nullptr);
  CHECK(plain->album_art() == nullptr);
  CHECK(plain->metadata(7) == nullptr);
  CHECK_EQ(*plain->metadata(12), "video/x-matroska");
  // A Matroska file of one sound.
  CHECK_EQ(*retriever(read_file("sine440-flac.mka"))->metadata(12), "audio/x-matroska");
  // Its own rate, being alone.
  CHECK_EQ(*retriever(read_file("sine440-cbr48.mp3"))->metadata(20), "48000");
  CHECK(retriever(Bytes(1000, 0x20)) == nullptr);
}

TEST(media_retriever_mp3_metadata) {
  auto r = retriever(read_file("cyrillic-tags.mp3"));
  CHECK(r != nullptr);
  if (*r->metadata(7) != "Утренняя песня о весне") {
    std::printf("  titre lu : %s\n", r->metadata(7)->c_str());
  }
  CHECK_EQ(*r->metadata(7), "Утренняя песня о весне");
  CHECK_EQ(*r->metadata(2), "Неизвестный исполнитель");
  CHECK_EQ(*r->metadata(1), "Лучшие записи нашего города");
  CHECK_EQ(*r->metadata(13), "Разные исполнители");
  CHECK_EQ(*r->metadata(0), "5/12");
  CHECK_EQ(*r->metadata(14), "1/2");
  CHECK_EQ(*r->metadata(8), "1998");
  CHECK_EQ(*r->metadata(6), "(17)");
  CHECK_EQ(*r->metadata(12), "audio/mpeg");
  CHECK(r->metadata(17) == nullptr);
  CHECK_EQ(r->album_art()->size(), size_t(98));
  VideoFrame f;
  std::string why;
  CHECK(!r->frame_at_time(-1, 2, f, &why));
}

TEST(media_retriever_pictures) {
  if (skip_without_avc()) return;
  auto r = retriever(read_file("numbered-tags.mp4"));
  CHECK(r != nullptr);
  // The three options that go to a sync sample.
  CHECK_EQ(at_time(*r, 0, 0), 0);
  CHECK_EQ(at_time(*r, 950'000, 0), 0);
  CHECK_EQ(at_time(*r, 950'000, 1), 10);
  CHECK_EQ(at_time(*r, 950'000, 2), 10);
  CHECK_EQ(at_time(*r, 1'500'000, 0), 10);
  CHECK_EQ(at_time(*r, 1'500'000, 1), kNoPicture);  // no sync sample behind that one
  // OPTION_CLOSEST: any picture, by its time.
  CHECK_EQ(at_time(*r, 0, 3), 0);
  CHECK_EQ(at_time(*r, 740'000, 3), 7);
  CHECK_EQ(at_time(*r, 760'000, 3), 8);
  CHECK_EQ(at_time(*r, 1'100'000, 3), 11);
  CHECK_EQ(at_time(*r, 60'000'000, 3), 19);
  // By their numbers: one after the other, from afar, back, up to the last one.
  for (const int i : {3, 4, 5, 6, 12, 13, 2, 18, 19}) CHECK_EQ(at_index(*r, i), i);
  CHECK_EQ(at_index(*r, 20), kNoPicture);
  CHECK_EQ(at_index(*r, 9), 9);
  // Without a time: the group whose first picture says more.
  CHECK_EQ(at_time(*r, -1, 2), 10);
  CHECK_EQ(at_time(*r, 0, 7), kNoPicture);

  VideoFrame f;
  std::string why;
  CHECK(r->frame_at_time(0, 2, f, &why));
  CHECK_EQ(f.width, 96);
  CHECK_EQ(f.height, 64);
  CHECK_EQ(f.display_width, 128);  // pixels of 4:3
  CHECK_EQ(f.display_height, 64);
  CHECK_EQ(f.rotation, 90);
  const auto grey = [](const VideoFrame& v, int x, int y) { return int(v.pixels[size_t(y * v.width + x)] & 0xff); };
  CHECK(grey(f, 72, 16) > 200);
  CHECK(grey(f, 72, 48) < 60);
  const VideoFrame t = turned(f);
  CHECK_EQ(t.width, 64);
  CHECK_EQ(t.height, 96);
  CHECK_EQ(t.display_width, 64);
  CHECK_EQ(t.display_height, 128);
  CHECK(grey(t, 48, 72) > 200);  // what was at the top right is at the bottom right
  CHECK(grey(t, 16, 72) < 60);
  f.rotation = 180;
  CHECK(grey(turned(f), 24, 48) > 200);
  f.rotation = 270;
  CHECK(grey(turned(f), 16, 24) > 200);
}

// The same pictures in three containers.
TEST(media_retriever_containers) {
  if (skip_without_avc()) return;
  VideoFrame mp4, mkv, fragments;
  std::string why;
  CHECK(retriever(read_file("testsrc2-sine440.mp4"))->frame_at_time(0, 2, mp4, &why));
  auto matroska = retriever(read_file("testsrc2-sine440.mkv"));
  CHECK(matroska->frame_at_time(0, 3, mkv, &why));
  CHECK(mp4.pixels == mkv.pixels);
  CHECK(matroska->frame_at_time(-1, 2, mkv, &why));
  CHECK(!matroska->frame_at_index(0, mkv, &why));  // MatroskaExtractor does not count them
  auto parts = retriever(read_file("testsrc2-sine440-frag.mp4"));
  CHECK(parts->frame_at_time(0, 0, fragments, &why));
  CHECK(mp4.pixels == fragments.pixels);
  CHECK(parts->frame_at_time(-1, 2, fragments, &why));
  // The other codecs: the last picture of the same clip, white, blue / green, red.
  const auto near = [](uint32_t pixel, int r, int g, int b) {
    return std::abs(int(pixel & 255) - r) < 28 && std::abs(int(pixel >> 8 & 255) - g) < 28 && std::abs(int(pixel >> 16 & 255) - b) < 28;
  };
  for (const char* name : {"quadrants-vp8.webm", "quadrants-vp9.webm", "quadrants-av1.mp4", "quadrants-hevc.mp4", "quadrants-mpeg4.mp4"}) {
    VideoFrame last;
    if (!retriever(read_file(name))->frame_at_time(1900000, 3, last, &why)) throw test::Failure(name + (" : " + why));
    CHECK_EQ(last.width, 96);
    CHECK_EQ(last.height, 64);
    const auto at = [&](int x, int y) { return last.pixels[size_t(y * 96 + x)]; };
    if (std::string(name).ends_with(".webm")) {  // MatroskaExtractor goes no further than the cue's key frame, black
      CHECK(near(at(20, 10), 0, 0, 0) && near(at(70, 50), 0, 0, 0));
      continue;
    }
    CHECK(near(at(20, 10), 255, 255, 255) && near(at(70, 10), 0, 0, 255) && near(at(20, 50), 0, 255, 0) && near(at(70, 50), 255, 0, 0));
    CHECK(retriever(read_file(name))->frame_at_time(0, 2, last, &why));
    CHECK(near(at(20, 10), 0, 0, 0));
  }
}

TEST(media_id3_versions) {
  const Bytes png = ascii("PNGbytes");
  // 2.2: names of three letters, "PIC" with its type in three.
  Format f = id3_metadata(tag(2, 0, frame(2, "TT2", ascii(std::string("\0Titre", 6))) + frame(2, "TP1", ascii(std::string("\0Qui", 4))) +
                                        frame(2, "PIC", ascii(std::string("\0PNG\3\0", 6)) + png)));
  CHECK_EQ(text(f, "title"), "Titre");
  CHECK_EQ(text(f, "artist"), "Qui");
  CHECK(buffer(f, "albumart") == png);
  // 2.3 in UTF-16, both ways; what fits in 8 bits is left to the detector of encodings.
  const Bytes snow = {1, 0xff, 0xfe, 0xea, 0x96, 0x03, 0xd8, 0x00, 0xdc, 0, 0};  // U+96EA, U+10C00
  f = id3_metadata(tag(3, 0, frame(3, "TIT2", snow) + frame(3, "TPE1", {1, 0xfe, 0xff, 0x96, 0xea}) +
                                 frame(3, "TALB", {1, 0xff, 0xfe, 0xe9, 0, 't', 0, 0xe9, 0})));
  CHECK_EQ(text(f, "title"), "\u96EA\U00010C00");
  CHECK_EQ(text(f, "artist"), "\u96EA");
  CHECK_EQ(text(f, "album"), "\xe9t\xe9");
  // 2.4: syncsafe sizes, a frame with its length said twice and its own unsynchronization; a compressed one is passed over.
  f = id3_metadata(tag(4, 0, frame(4, "TIT2", be(5, 4) + Bytes{3, 0xc3, 0xbf, 'a', 'b'}, 1) +
                                 frame(4, "TPE1", ascii("\3zlib"), 8) + frame(4, "TPE2", Bytes(1, 3) + Bytes(200, 'x'))));
  CHECK_EQ(text(f, "title"), "\u00ff" "ab");
  CHECK_EQ(text(f, "artist"), "(absent)");
  CHECK_EQ(text(f, "albumartist"), std::string(200, 'x'));
  // The same sizes written by an iTunes that did not know: 200 is no syncsafe number.
  f = id3_metadata(tag(4, 0, ascii("TIT2") + be(201, 4) + be(0, 2) + Bytes(1, 0) + Bytes(200, 'y')));
  CHECK_EQ(text(f, "title"), std::string(200, 'y'));
  // Unsynchronized as a whole.
  f = id3_metadata(tag(3, 0x80, frame(3, "TIT2", {0, 0xff, 'z'}) + Bytes(20, 0)));
  CHECK_EQ(text(f, "title"), "\xffz");
  f = id3_metadata(tag(3, 0x80, ascii("TIT2") + be(3, 4) + be(0, 2) + Bytes{0, 0xff, 0, 0xe0} + Bytes(20, 0)));
  CHECK_EQ(text(f, "title"), "\xff\xe0");

  // Version 1, at the end of the file; its track number is in the last bytes of its comment.
  Bytes v1 = ascii("TAG");
  const auto field = [&](const char* s, size_t n) {
    Bytes b = ascii(s);
    b.resize(n);
    v1 = v1 + b;
  };
  field("Vieux titre", 30), field("Artiste", 30), field("Album", 30), field("1987", 4), field("rien", 28);
  v1 = v1 + Bytes{0, 9, 17};
  CHECK_EQ(v1.size(), size_t(128));
  f = id3_metadata(Bytes(500, 1) + v1);
  CHECK_EQ(text(f, "title"), "Vieux titre");
  CHECK_EQ(text(f, "year"), "1987");
  CHECK_EQ(text(f, "cdtracknum"), "9");
  CHECK_EQ(text(f, "genre"), "17");
  CHECK_EQ(text(id3_metadata(Bytes(500, 1) + v1, true), "title"), "(absent)");
}

TEST(media_mp4_tags_boxes) {
  const auto code = [](const char* s) { return be32_at(ascii(s), 0); };
  Format f;
  Mp4Tags tags(f);
  // 3GPP: a language, then UTF-8 or UTF-16 behind its mark.
  const Bytes head = be(0, 4) + be(0x15c7, 2);
  CHECK(tags.third_generation(code("titl"), head + ascii("Caf\xc3\xa9") + Bytes(1, 0)));
  CHECK(tags.third_generation(code("perf"), head + Bytes{0xfe, 0xff, 0x96, 0xea, 0, 0}));
  CHECK(tags.third_generation(code("albm"), head + ascii("Disque") + Bytes{0, 4}));
  CHECK(tags.third_generation(code("yrrc"), be(0, 4) + be(2003, 2)));
  CHECK(!tags.third_generation(code("titl"), be(0, 4)));
  CHECK_EQ(text(f, "title"), "Café");
  CHECK_EQ(text(f, "artist"), "\u96EA");
  CHECK_EQ(text(f, "album"), "Disque");
  CHECK_EQ(text(f, "cdtracknum"), "4");
  CHECK_EQ(text(f, "year"), "2003");
  // iTunes: what is there already stays; its genres count from 1.
  CHECK(tags.itunes(code("\251nam"), be(1, 4) + be(0, 4) + ascii("Autre")));
  CHECK_EQ(text(f, "title"), "Café");
  CHECK(tags.itunes(code("gnre"), be(0, 4) + be(0, 4) + be(18, 2)));
  CHECK_EQ(text(f, "genre"), "17");
  CHECK(tags.itunes(code("cpil"), be(21, 4) + be(0, 4) + be(1, 1)));
  CHECK_EQ(text(f, "compilation"), "1");
  CHECK(tags.itunes(code("disk"), be(0, 4) + be(0, 4) + be(0, 2) + be(2, 2) + be(3, 2)));
  CHECK_EQ(text(f, "discnum"), "2/3");
  // Where it was: the slash some leave out; when: seconds since 1904.
  CHECK(tags.location(be(8, 2) + be(0x15c7, 2) + ascii("+1.5-2.5")));
  CHECK_EQ(text(f, "location"), "+1.5-2.5/");
  CHECK(!tags.location(be(50, 2) + be(0, 2) + ascii("+1.5-2.5")));
  constexpr uint64_t k1970 = 2'082'844'800;
  tags.date(k1970);
  CHECK_EQ(text(f, "date"), "19700101T000000.000Z");
  tags.date(k1970 + 951'782'400);
  CHECK_EQ(text(f, "date"), "20000229T000000.000Z");
  tags.date(0);
  CHECK_EQ(text(f, "date"), "19040101T000000.000Z");
  // The rate a camera filmed at, under QuickTime's names.
  const Bytes name = ascii("com.android.capture.fps");
  CHECK(tags.keys(be(0, 4) + be(1, 4) + be(name.size() + 8, 4) + ascii("mdta") + name));
  CHECK(tags.key_value(1, be(20, 4) + ascii("data") + be(23, 4) + be(0, 4) + be(0x43700000, 4)));
  CHECK_EQ(text(f, "capture-rate"), "240.000000");
  CHECK(!tags.key_value(2, be(20, 4) + ascii("data") + be(23, 4) + be(0, 4) + be(0x43700000, 4)));
}

TEST(media_tag_encodings) {
  const auto converted = [](Tags tags) {
    bridge::media::detect_and_convert(tags);
    std::string out;
    for (const auto& [name, value] : tags) out += (out.empty() ? "" : "|") + name + "=" + value;
    return out;
  };
  CHECK_EQ(converted({}), "");
  CHECK_EQ(converted({{"title", "Plain title"}, {"year", "1999"}, {"album", ""}}), "title=Plain title|year=1999");
  CHECK_EQ(converted({{"title", "Déjà vu à la plage"}, {"artist", "L'été"}}), "title=Déjà vu à la plage|artist=L'été");
  // ISO-8859-1.
  CHECK_EQ(converted({{"title", "D\xe9j\xe0 vu \xe0 la plage cet \xe9t\xe9"}, {"artist", "Les \xe9toiles de la for\xeat"}}),
           "title=Déjà vu à la plage cet été|artist=Les étoiles de la forêt");
  // Shift_JIS: "日本の歌" and "東京の夜の雨が降る街".
  CHECK_EQ(converted({{"title", "\x93\xfa\x96\x7b\x82\xcc\x89\xcc"},
                      {"artist", "\x93\x8c\x8b\x9e\x82\xcc\x96\xe9\x82\xcc\x89\x4a\x82\xaa\x8d\x7e\x82\xe9\x8a\x58"}}),
           "title=日本の歌|artist=東京の夜の雨が降る街");
  // GBK: "我们的歌" and "中国人民的生活在这个城市".
  CHECK_EQ(converted({{"title", "\xce\xd2\xc3\xc7\xb5\xc4\xb8\xe8"},
                      {"artist", "\xd6\xd0\xb9\xfa\xc8\xcb\xc3\xf1\xb5\xc4\xc9\xfa\xbb\xee\xd4\xda\xd5\xe2\xb8\xf6\xb3\xc7\xca\xd0"}}),
           "title=我们的歌|artist=中国人民的生活在这个城市");
}

// Damaged files: an answer or none, soon.
TEST(media_retriever_hostile) {
  const auto start = std::chrono::steady_clock::now();
  std::mt19937 random(20261228);
  for (const char* name : {"numbered-tags.mp4", "cyrillic-tags.mp3"}) {
    const Bytes good = read_file(name);
    // The tags are at the end of the one, at the beginning of the other.
    const size_t from = std::string(name).ends_with(".mp4") ? find_box(good, "moov") : 0;
    const size_t to = from ? good.size() : 500;
    for (int i = 0; i < 400; ++i) {
      Bytes file = good;
      for (uint32_t n = 1 + random() % 4; n > 0; --n) file[from + random() % (to - from)] = uint8_t(random());
      if (i % 10 == 0) file.resize(from + random() % (file.size() - from));
      std::string error;
      auto r = Retriever::open(std::make_shared<MemorySource>(std::move(file)), &error);
      if (!r) continue;
      all_of(*r);
      r->album_art();
      VideoFrame f;
      if (i % 20 == 0) r->frame_at_time(int64_t(random() % 3'000'000), int32_t(random() % 4), f, &error);
    }
  }
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(20));
}
