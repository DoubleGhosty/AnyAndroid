// The printers of the device (framework-bridge/host_printers.h) by the simulated ones: what AA_HOST_PRINTERS takes, what they can
// do, the pages they are given, whole or not. Windows is never asked anything here.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "framework-bridge/host_printers.h"
#include "test.h"

namespace printers = aa::bridge::printers;
using Kind = printers::Options::Kind;

namespace {

constexpr int kA4 = 9, kLetter = 1;

void use(const char* text) { printers::configure(printers::parse_options(text)); }

printers::Ticket ticket(const char* printer, int paper, bool landscape = false) {
  printers::Ticket t;
  t.printer = printer;
  t.title = "Essai";
  t.paper = paper;
  t.landscape = landscape;
  t.resolution = {100, 100};
  return t;
}

}  // namespace

TEST(host_printers_options) {
  CHECK(printers::parse_options(nullptr).kind == Kind::kWindows);
  CHECK(printers::parse_options("").kind == Kind::kWindows);
  const auto two = printers::parse_options("Bureau Couloir:gray");
  CHECK(two.kind == Kind::kSimulated);
  CHECK_EQ(two.printers.size(), size_t(2));
  CHECK_EQ(two.printers[1].name, std::string("Couloir"));
  CHECK(two.printers[0].color && !two.printers[1].color);
  // Nonsense never reaches the printers of the PC.
  for (const char* none : {"none", " ", "Bureau:blue", ":gray", "Bureau Bureau:gray"}) {
    CHECK(printers::parse_options(none).kind == Kind::kNone);
    CHECK(printers::parse_options(none).printers.empty());
  }
}

TEST(host_printers_one_of_windows) {
  const auto one = printers::parse_options("windows:Une imprimante|C:/essai (1).pdf");
  CHECK(one.kind == Kind::kWindows);
  CHECK_EQ(one.only, std::string("Une imprimante"));
  CHECK_EQ(one.file, std::string("C:/essai (1).pdf"));
  CHECK(printers::parse_options("windows:").kind == Kind::kNone);
  CHECK(printers::parse_options("windows:|C:/essai.pdf").kind == Kind::kNone);
  // A name that Windows does not have: the others, whatever they are, are neither listed, nor asked, nor sent anything.
  use("windows:Aucune de ce nom, sans doute");
  CHECK(printers::list().empty());
  CHECK(!printers::describe("Une autre"));
  std::string why;
  CHECK(!printers::open(ticket("Une autre", kA4), why));
  CHECK_EQ(why, std::string("imprimante écartée par AA_HOST_PRINTERS"));
  use("none");
}

TEST(host_printers_what_they_can_do) {
  use("Bureau Couloir:gray");
  const auto found = printers::list();
  CHECK_EQ(found.size(), size_t(2));
  CHECK(found[0].name == "Bureau" && found[0].is_default && !found[1].is_default);
  const auto color = printers::describe("Bureau"), gray = printers::describe("Couloir");
  CHECK(color && gray && color->color && !gray->color);
  CHECK(color && color->papers.size() == 2 && color->papers[color->paper].name == "A4");
  CHECK(!printers::describe("Grenier"));
  use("none");
  CHECK(printers::list().empty());
  CHECK(!printers::describe("Bureau"));
}

TEST(host_printers_document) {
  use("Bureau");
  std::string why;
  const auto upright = printers::open(ticket("Bureau", kA4), why);
  const auto lying = printers::open(ticket("Bureau", kA4, true), why);
  CHECK(upright && lying);
  if (!upright || !lying) return;
  // 8.268 x 11.693 inches at 100 dots, less a quarter of an inch on each side.
  CHECK_EQ(upright->width, 776);
  CHECK_EQ(upright->height, 1119);
  CHECK(lying->width == upright->height && lying->height == upright->width && upright->left == 25 && upright->top == 25);
  CHECK(upright->start_page());
  const std::vector<uint32_t> band(size_t(upright->width) * 100, 0xFF0000FFu);
  CHECK(upright->band(0, 100, band.data()));
  CHECK(upright->band(upright->height - 100, 100, band.data()));
  CHECK(!upright->band(upright->height - 99, 100, band.data()));
  CHECK(!upright->band(-1, 100, band.data()));
  CHECK(!upright->band(0, 0, band.data()));
  CHECK(upright->end_page());
  CHECK(upright->finish());
  CHECK(!printers::open(ticket("Grenier", kLetter), why));
  CHECK(!why.empty());
  CHECK(!printers::open(ticket("Bureau", 12345), why));
  use("none");
  CHECK(!printers::open(ticket("Bureau", kA4), why));
}
