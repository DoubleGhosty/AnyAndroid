#include <algorithm>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "apk-inspector/apk.h"
#include "apk-inspector/axml.h"
#include "apk-inspector/elf.h"
#include "apk-inspector/inflate.h"
#include "apk-inspector/manifest.h"
#include "apk-inspector/zip_reader.h"
#include "axml_writer.h"
#include "common/bytes.h"
#include "test.h"
#include "xml_text.h"
#include "zip_writer.h"

#include "deflate_vector.inc"
#include "third_party/miniz/miniz.h"

using namespace aa;

namespace {

std::vector<uint8_t> bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

std::string dynamic_plaintext() {
  std::string s;
  for (int i = 0; i < 200; ++i) s += "Ligne " + std::to_string(i) + " : AnyAndroid exécute du bytecode Dalvik sur Windows. ";
  return s;
}

const char* kManifest = R"(<?xml version="1.0" encoding="utf-8"?>
<!-- commentaire -->
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="com.example.test" android:versionCode="42" android:versionName="1.2 &amp; plus">
  <uses-sdk android:minSdkVersion="21" android:targetSdkVersion="34"/>
  <uses-permission android:name="android.permission.INTERNET"/>
  <uses-feature android:name="android.hardware.camera" android:required="false"/>
  <application android:label="Démo" android:debuggable="true">
    <activity android:name=".MainActivity" android:exported="true">
      <intent-filter>
        <action android:name="android.intent.action.MAIN"/>
        <category android:name="android.intent.category.LAUNCHER"/>
      </intent-filter>
    </activity>
    <activity android:name="Second"/>
    <service android:name="com.other.Svc"/>
  </application>
</manifest>)";

}  // namespace

TEST(inflate_dynamic_huffman_vector) {
  std::string expected = dynamic_plaintext();
  auto out = apk::inflate_raw(std::span(kDynamicDeflate, sizeof kDynamicDeflate), expected.size());
  CHECK(std::string(out.begin(), out.end()) == expected);
  // A wrong expected size is refused (bounds memory use on hostile input).
  CHECK_THROWS(apk::inflate_raw(std::span(kDynamicDeflate, sizeof kDynamicDeflate), expected.size() - 1), FormatError);
  CHECK_THROWS(apk::inflate_raw(std::span(kDynamicDeflate, 100), expected.size()), FormatError);
}

TEST(deflate_fixed_round_trip) {
  for (const std::string& s : {std::string(), std::string("a"), dynamic_plaintext(), std::string(100000, 'z')}) {
    auto in = bytes(s);
    auto packed = tool::deflate_fixed(in);
    auto out = apk::inflate_raw(packed, in.size());
    CHECK(out == in);
  }
}

// The table-driven decoder against miniz's compressor: every level (stored, fixed and dynamic
// blocks, long and overlapping matches), then truncations, which must all be refused.
TEST(inflate_matches_miniz_streams) {
  std::vector<uint8_t> in;
  uint32_t x = 12345;
  for (int i = 0; i < 300000; ++i) {
    x = x * 1103515245u + 12345u;
    // Runs, text and noise: short and long codes, matches at every distance.
    if (i % 5000 < 1500) {
      in.push_back(uint8_t('a' + (i / 7) % 3));
    } else if (i % 5000 < 3500) {
      in.push_back(uint8_t(dynamic_plaintext()[size_t(i) % 1000]));
    } else {
      in.push_back(uint8_t(x >> 24));
    }
  }
  for (int level : {0, 1, 6, 9}) {
    size_t packed_len = 0;
    void* p = tdefl_compress_mem_to_heap(in.data(), in.size(), &packed_len, tdefl_create_comp_flags_from_zip_params(level, -15, 0));
    CHECK(p != nullptr);
    std::vector<uint8_t> packed(static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + packed_len);
    mz_free(p);
    CHECK(apk::inflate_raw(packed, in.size()) == in);
    CHECK_THROWS(apk::inflate_raw(packed, in.size() - 1), FormatError);
    CHECK_THROWS(apk::inflate_raw(packed, in.size() + 1), FormatError);
    for (size_t cut : {size_t(1), size_t(7), packed.size() / 2, packed.size() - 1}) {
      CHECK_THROWS(apk::inflate_raw(std::span(packed.data(), cut), in.size()), FormatError);
    }
  }
}

TEST(zip_round_trip_and_crc) {
  tool::ZipWriter w;
  w.add("a.txt", bytes("bonjour"), false);
  w.add("dir/b.txt", bytes(dynamic_plaintext()), true);
  auto zip = apk::ZipArchive::open(w.finish());
  CHECK_EQ(zip->entries().size(), size_t(2));
  CHECK(zip->read("a.txt") == bytes("bonjour"));
  CHECK(zip->read("dir/b.txt") == bytes(dynamic_plaintext()));
  CHECK_EQ(zip->find("dir/b.txt")->method, uint16_t(8));
  CHECK(zip->find("absent") == nullptr);
}

// An archive read in place (an APEX of a system image): the same entries and the same checks as
// one held in memory, without reading the entries that are not asked for.
TEST(zip_read_in_place) {
  tool::ZipWriter w;
  w.add("stored.bin", bytes(dynamic_plaintext()), false);
  w.add("packed.bin", bytes(dynamic_plaintext()), true);
  tool::ZipWriter::Options bad;
  bad.compress = false;
  bad.corrupt_crc = true;
  w.add("bad.bin", bytes("donnees"), bad);
  // More than the 64 KiB the end of the archive is looked for in.
  w.add("large.bin", std::vector<uint8_t>(300000, 7), false);
  const std::vector<uint8_t> data = w.finish();
  auto whole = apk::ZipArchive::open(data);
  uint64_t bytes_read = 0;
  auto reader = [&](const std::vector<uint8_t>& d) {
    return [&bytes_read, &d](uint64_t offset, std::span<uint8_t> out) {
      CHECK(offset <= d.size() && out.size() <= d.size() - offset);
      bytes_read += out.size();
      std::copy_n(d.begin() + std::ptrdiff_t(offset), out.size(), out.begin());
    };
  };
  auto zip = apk::ZipArchive::open(data.size(), reader(data));
  CHECK(bytes_read < 70000);
  CHECK(zip->raw().empty());
  CHECK_EQ(zip->entries().size(), whole->entries().size());
  for (size_t i = 0; i < zip->entries().size(); ++i) {
    const apk::ZipEntry &a = zip->entries()[i], &b = whole->entries()[i];
    CHECK_EQ(a.name, b.name);
    CHECK_EQ(a.data_offset, b.data_offset);
    CHECK_EQ(a.crc32, b.crc32);
    CHECK_EQ(a.uncompressed_size, b.uncompressed_size);
  }
  for (const char* name : {"stored.bin", "packed.bin", "large.bin"}) CHECK(zip->read(name) == whole->read(name));
  CHECK_THROWS(zip->read("bad.bin"), FormatError);

  // Cut or altered anywhere, both ways refuse it or agree on what it holds.
  tool::ZipWriter s;
  s.add("a", bytes("bonjour"), false);
  s.add("b", bytes(dynamic_plaintext()), true);
  const std::vector<uint8_t> small = s.finish();
  auto outcome = [](const std::function<std::unique_ptr<apk::ZipArchive>()>& open) {
    std::string r;
    try {
      auto z = open();
      for (const auto& e : z->entries()) {
        r += e.name + ":" + std::to_string(e.data_offset) + ":";
        try {
          auto content = z->read(e);
          r.append(content.begin(), content.end());
        } catch (const FormatError&) {
          r += "refusé";
        }
      }
    } catch (const FormatError&) {
      r = "archive refusée";
    }
    return r;
  };
  size_t refused = 0;
  for (size_t i = 0; i < small.size(); ++i) {
    std::vector<uint8_t> cut(small.begin(), small.begin() + std::ptrdiff_t(i));
    std::vector<uint8_t> altered = small;
    altered[i] ^= 0x41;
    for (const auto* d : {&cut, &altered}) {
      std::string in_memory = outcome([&] { return apk::ZipArchive::open(*d); });
      CHECK(in_memory == outcome([&] { return apk::ZipArchive::open(d->size(), reader(*d)); }));
      refused += in_memory == "archive refusée";
    }
  }
  CHECK(refused >= small.size());  // every cut one at least
}

// An entry stored without compression is used where it is (the DEX files of the boot class path),
// with the same checks as when it is read.
TEST(zip_stored_entries_in_place) {
  tool::ZipWriter w;
  w.add("stored.bin", bytes(dynamic_plaintext()), false);
  w.add("packed.bin", bytes(dynamic_plaintext()), true);
  w.add("empty.bin", {}, false);
  tool::ZipWriter::Options bad;
  bad.compress = false;
  bad.corrupt_crc = true;
  w.add("bad.bin", bytes("donnees"), bad);
  auto data = std::make_shared<const std::vector<uint8_t>>(w.finish());
  std::weak_ptr<const std::vector<uint8_t>> alive = data;
  const std::span<const uint8_t> all(*data);
  auto zip = apk::ZipArchive::open(std::move(data), all);
  auto stored = zip->stored(*zip->find("stored.bin"));
  CHECK(std::vector<uint8_t>(stored.begin(), stored.end()) == bytes(dynamic_plaintext()));
  CHECK(stored.data() >= all.data() && stored.data() + stored.size() <= all.data() + all.size());  // no copy
  CHECK(zip->stored(*zip->find("packed.bin")).data() == nullptr);
  CHECK(zip->stored(*zip->find("empty.bin")).empty());
  CHECK_THROWS(zip->stored(*zip->find("bad.bin")), FormatError);
  CHECK(!alive.expired());
  zip.reset();
  CHECK(alive.expired());
}

TEST(zip_rejects_malformed) {
  CHECK_THROWS(apk::ZipArchive::open(bytes("pas une archive du tout, vraiment pas")), FormatError);
  {
    tool::ZipWriter w;
    tool::ZipWriter::Options o;
    o.corrupt_crc = true;
    w.add("x", bytes("data"), o);
    auto zip = apk::ZipArchive::open(w.finish());
    CHECK_THROWS(zip->read("x"), FormatError);
  }
  {
    tool::ZipWriter w;
    w.add("x", bytes("1"));
    w.add("x", bytes("2"));
    CHECK_THROWS(apk::ZipArchive::open(w.finish()), FormatError);
  }
  {
    tool::ZipWriter w;
    tool::ZipWriter::Options o;
    o.declared_size_override = 3ull << 30;
    w.add("bomb", std::vector<uint8_t>(1000, 0), o);
    CHECK_THROWS(apk::ZipArchive::open(w.finish()), FormatError);
  }
  {
    tool::ZipWriter w;
    w.add("ok", bytes("1"));
    auto data = w.finish();
    data.resize(data.size() - 5);  // truncated end of central directory
    CHECK_THROWS(apk::ZipArchive::open(data), FormatError);
  }
}

TEST(zip_flags_unsafe_names) {
  CHECK(apk::is_unsafe_entry_name("../evil"));
  CHECK(apk::is_unsafe_entry_name("a/../../evil"));
  CHECK(apk::is_unsafe_entry_name("/abs"));
  CHECK(apk::is_unsafe_entry_name("C:/x"));
  CHECK(apk::is_unsafe_entry_name("a\\b"));
  CHECK(!apk::is_unsafe_entry_name("res/layout/main.xml"));
  CHECK(!apk::is_unsafe_entry_name("a..b/c"));
  tool::ZipWriter w;
  w.add("../../evil.txt", bytes("x"));
  auto zip = apk::ZipArchive::open(w.finish());
  CHECK(zip->entries()[0].unsafe_name);
  CHECK(!zip->warnings().empty());
}

TEST(axml_round_trip_utf16_and_utf8) {
  for (bool utf8 : {false, true}) {
    auto bin = tool::compile_axml(tool::parse_xml_text(kManifest), {utf8});
    auto doc = apk::parse_axml(bin);
    CHECK_EQ(doc.root->name, std::string("manifest"));
    apk::Manifest m = apk::parse_manifest(doc);
    CHECK_EQ(m.package, std::string("com.example.test"));
    CHECK_EQ(m.version_code, int64_t(42));
    CHECK_EQ(m.version_name, std::string("1.2 & plus"));
    CHECK_EQ(m.min_sdk, 21);
    CHECK_EQ(m.target_sdk, 34);
    CHECK_EQ(m.app_label, std::string("Démo"));
    CHECK(m.debuggable);
    CHECK_EQ(m.permissions.size(), size_t(1));
    CHECK_EQ(m.features.size(), size_t(1));
    CHECK(!m.features[0].required);
    CHECK_EQ(m.activities.size(), size_t(2));
    CHECK_EQ(m.activities[1].name, std::string("com.example.test.Second"));
    CHECK_EQ(m.services.size(), size_t(1));
    CHECK(m.launcher_activity().has_value());
    CHECK_EQ(*m.launcher_activity(), std::string("com.example.test.MainActivity"));
    CHECK(m.activities[0].exported.value_or(false));
  }
}

TEST(axml_rejects_garbage) {
  CHECK_THROWS(apk::parse_axml(bytes("garbage!")), FormatError);
  auto bin = tool::compile_axml(tool::parse_xml_text(kManifest));
  // Truncations anywhere must fail cleanly, never crash.
  for (size_t n = 0; n < bin.size(); n += 7) {
    std::vector<uint8_t> cut(bin.begin(), bin.begin() + long(n));
    try {
      apk::parse_axml(cut);
    } catch (const FormatError&) {
    }
  }
}

TEST(elf_header_inspection) {
  std::vector<uint8_t> elf(64, 0);
  elf[0] = 0x7f, elf[1] = 'E', elf[2] = 'L', elf[3] = 'F', elf[4] = 2, elf[5] = 1;
  elf[16] = 3;
  elf[18] = 183;
  auto info = apk::inspect_elf(elf);
  CHECK(info.valid);
  CHECK_EQ(info.machine, std::string("aarch64"));
  CHECK_EQ(info.bits, 64);
  CHECK_EQ(apk::abi_machine("arm64-v8a"), std::string("aarch64"));
  CHECK(!apk::inspect_elf(bytes("MZ not elf at all")).valid);
}
