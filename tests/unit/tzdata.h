#pragma once
// A tzdata file (bionic's format) with one zone, Test/Paris, for the tests of time.h (ndk_time.c):
// local mean time until 1906, the changes of 1995 and 1996, then the European Union's rule.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace aa::test {

inline std::vector<uint8_t> tzdata() {
  std::string zone;
  const auto word = [](std::string& s, uint64_t v, int bytes) {
    while (bytes--) s += char(v >> (8 * bytes));
  };
  constexpr char kNames[] = "LMT\0CET\0CEST";
  constexpr int64_t kChanges[] = {-2000000000, 796179600, 811904400, 828234000, 846378000};
  for (const int width : {4, 8}) {  // the data for 32-bit times, which readers skip, then 64-bit
    zone += std::string("TZif2") + std::string(15, '\0');
    for (const uint32_t count : {0u, 0u, 0u, 5u, 3u, uint32_t(sizeof kNames)}) word(zone, count, 4);
    for (const int64_t at : kChanges) word(zone, uint64_t(at), width);
    zone += {1, 2, 1, 2, 1};
    const struct {
      uint32_t offset;
      char dst, name;
    } types[] = {{561, 0, 0}, {3600, 0, 4}, {7200, 1, 8}};
    for (const auto& t : types) {
      word(zone, t.offset, 4);
      zone += {t.dst, t.name};
    }
    zone.append(kNames, sizeof kNames);
  }
  zone += "\nCET-1CEST,M3.5.0,M10.5.0/3\n";

  std::string file("tzdata2025a\0", 12);
  constexpr uint32_t kIndex = 24, kEntry = 52;
  for (const uint32_t at : {kIndex, kIndex + kEntry, kIndex + kEntry}) word(file, at, 4);
  std::string name = "Test/Paris";
  name.resize(40);
  file += name;
  for (const uint32_t v : {0u, uint32_t(zone.size()), 0u}) word(file, v, 4);
  file += zone;
  return {file.begin(), file.end()};
}

}  // namespace aa::test
