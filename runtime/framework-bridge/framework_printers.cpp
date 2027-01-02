// aa.host.HostPrinters: the printers of the PC (host_printers.h), for the print service of the device and the package manager.
// Handle table: 0x115D (one entry per document being printed, in HostPrinters.Document.handle).
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "framework-bridge/handles.h"
#include "framework-bridge/host_printers.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::NativeArgs;
using rt::Runtime;

HandleTable<printers::Document>& documents() {
  static auto* t = new HandleTable<printers::Document>(0x115D);  // never destroyed
  return *t;
}

void put(Runtime& rt, Handle array, size_t index, Handle value) {
  std::memcpy(rt.array(array, "out").data.data() + index * sizeof value, &value, sizeof value);
}

Handle int_array(Runtime& rt, const std::vector<int32_t>& values) {
  const Handle array = rt.new_array("[I", int32_t(values.size()));
  if (!values.empty()) std::memcpy(rt.array(array, "int[]").data.data(), values.data(), values.size() * sizeof values[0]);
  return array;
}

// A step of the document `handle`, without the lock: the driver takes its time.
template <typename Step>
uint64_t step(Runtime& rt, int64_t handle, Step run) {
  const auto document = documents().get(handle);
  bool done = false;
  if (document) rt.run_blocking([&] { done = run(*document); });
  return rt::ret_int(done ? 1 : 0);
}

}  // namespace

void register_framework_printers(rt::NativeRegistry& r) {
  const char* host = "Laa/host/HostPrinters;";
  // name, "1" for the default one.
  r.bind(host, "nativeList", "()[Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    std::vector<printers::Printer> found;
    rt.run_blocking([&] { found = printers::list(); });
    std::vector<std::string> flat;
    for (const auto& p : found) {
      flat.push_back(p.name);
      flat.push_back(p.is_default ? "1" : "0");
    }
    return rt::ret_obj(string_array(rt, flat));
  });
  // (name, text): the numbers, in the order HostPrinters.Details reads them, or null; text[0] the description and then the
  // names of the papers.
  r.bind(host, "nativeDescribe", "(Ljava/lang/String;[[Ljava/lang/String;)[I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const std::string name = rt.string_utf8(a.h(0));
    const Handle text = a.h(1);
    std::optional<printers::Details> d;
    rt.run_blocking([&] { d = printers::describe(name); });
    if (!d) return rt::ret_obj(0);
    std::vector<std::string> names{d->description};
    std::vector<int32_t> n{int32_t(d->state), d->color, d->usually_color, d->duplex, d->usual_duplex, d->max_copies,
                           d->left, d->top, d->right, d->bottom, int32_t(d->paper), int32_t(d->papers.size())};
    for (const auto& p : d->papers) {
      names.push_back(p.name);
      n.insert(n.end(), {p.id, p.width, p.height});
    }
    n.push_back(int32_t(d->resolution));
    for (const auto& dots : d->resolutions) n.insert(n.end(), {dots.x, dots.y});
    put(rt, text, 0, string_array(rt, names));
    return rt::ret_obj(int_array(rt, n));
  });
  // (printer, title, file, {paper, landscape, dots x, dots y, colour, duplex, copies}, out): the document, 0 without one; out[0]
  // its {width, height, left, top, dots x, dots y, copies}, or out[1] why there is none.
  r.bind(host, "nativeOpen", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;[I[Ljava/lang/Object;)J",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           printers::Ticket ticket;
           ticket.printer = rt.string_utf8(a.h(0));
           ticket.title = rt.string_utf8(a.h(1));
           ticket.file = rt.string_utf8(a.h(2));
           int32_t n[7] = {};
           std::memcpy(n, rt.array(a.h(3), "int[]").data.data(), sizeof n);
           ticket.paper = n[0];
           ticket.landscape = n[1] != 0;
           ticket.resolution = {n[2], n[3]};
           ticket.color = n[4] != 0;
           ticket.duplex = n[5];
           ticket.copies = n[6];
           const Handle out = a.h(4);
           std::shared_ptr<printers::Document> document;
           std::string why;
           rt.run_blocking([&] { document = printers::open(ticket, why); });
           if (!document) {
             put(rt, out, 1, rt.new_string_utf8(why));
             return rt::ret_long(0);
           }
           put(rt, out, 0, int_array(rt, {document->width, document->height, document->left, document->top, document->resolution.x,
                                          document->resolution.y, document->copies}));
           return rt::ret_long(documents().add(std::move(document)));
         });
  r.bind(host, "nativeStartPage", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return step(rt, a.i64(0), [](printers::Document& d) { return d.start_page(); });
  });
  // (document, first line, lines, pixels): one band of the page, as wide as it is.
  r.bind(host, "nativeBand", "(JII[I)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int32_t y = a.i32(2), rows = a.i32(3);
    const auto& array = rt.array(a.h(4), "int[]");
    std::vector<uint32_t> pixels(array.data.size() / sizeof(uint32_t));
    if (!pixels.empty()) std::memcpy(pixels.data(), array.data.data(), pixels.size() * sizeof pixels[0]);
    return step(rt, a.i64(0), [&](printers::Document& d) {
      return rows > 0 && size_t(rows) * size_t(d.width) <= pixels.size() && d.band(y, rows, pixels.data());
    });
  });
  r.bind(host, "nativeEndPage", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return step(rt, a.i64(0), [](printers::Document& d) { return d.end_page(); });
  });
  r.bind(host, "nativeFinish", "(J)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return step(rt, a.i64(0), [](printers::Document& d) { return d.finish(); });
  });
  // What is not finished is given up.
  r.bind(host, "nativeClose", "(J)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const int64_t handle = a.i64(0);
    rt.run_blocking([&] { documents().remove(handle); });
    return 0;
  });
}

}  // namespace aa::bridge
