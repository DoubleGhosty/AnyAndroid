// The images of a layer shared between two processes: see shared_frames.h.
#include <windows.h>

#include "framework-bridge/shared_frames.h"

#include <atomic>
#include <cstring>
#include <utility>

namespace aa::bridge {

namespace {

// What the mapping starts with.
struct SharedFrames {
  static constexpr uint32_t kIndex = 3, kFresh = 4;
  std::atomic<uint32_t> latest;  // the index of the image that changes hands, with kFresh until it is read
  struct {
    uint32_t width, height, format;
  } images[3];
};
static_assert(std::atomic<uint32_t>::is_always_lock_free);

constexpr size_t kHeader = 4096;  // the images then start on a page
static_assert(sizeof(SharedFrames) <= kHeader);

size_t mapping_bytes(size_t pixels) { return kHeader + 3 * pixels * 4; }
SharedFrames& header(const SharedMapping& m) { return *static_cast<SharedFrames*>(m.view()); }
uint32_t* image(const SharedMapping& m, size_t pixels, uint32_t index) {
  return reinterpret_cast<uint32_t*>(static_cast<char*>(m.view()) + kHeader) + size_t(index) * pixels;
}

}  // namespace

SharedMapping::~SharedMapping() {
  if (view_) UnmapViewOfFile(view_);
  if (handle_) CloseHandle(handle_);
}

bool SharedMapping::map(size_t bytes) {
  if (handle_) view_ = MapViewOfFile(handle_, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, bytes);
  return view_ != nullptr;
}

bool SharedMapping::create(const std::string& name, size_t bytes) {
  handle_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, DWORD(uint64_t(bytes) >> 32), DWORD(bytes),
                               std::wstring(name.begin(), name.end()).c_str());
  return map(bytes);
}

bool SharedMapping::open(const std::string& name, size_t bytes) {
  handle_ = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, std::wstring(name.begin(), name.end()).c_str());
  return map(bytes);  // refused beyond the mapping's own size
}

std::unique_ptr<SharedFrameWriter> SharedFrameWriter::create(const std::string& name, size_t pixels) {
  auto w = std::make_unique<SharedFrameWriter>();
  if (!w->mapping_.create(name, mapping_bytes(pixels))) return nullptr;
  w->name_ = name;
  w->pixels_ = pixels;
  header(w->mapping_).latest.store(1, std::memory_order_release);  // 0 is written first, 2 is the reader's
  return w;
}

bool SharedFrameWriter::write(const uint32_t* pixels, uint32_t width, uint32_t height, uint32_t format) {
  SharedFrames& h = header(mapping_);
  std::memcpy(image(mapping_, pixels_, writing_), pixels, pixels_ * 4);
  h.images[writing_] = {width, height, format};
  const uint32_t old = h.latest.exchange(writing_ | SharedFrames::kFresh, std::memory_order_acq_rel);
  writing_ = old & SharedFrames::kIndex;
  return (old & SharedFrames::kFresh) == 0;
}

std::unique_ptr<SharedFrameReader> SharedFrameReader::open(const std::string& name, size_t pixels) {
  auto r = std::make_unique<SharedFrameReader>();
  if (!r->mapping_.open(name, mapping_bytes(pixels))) return nullptr;
  r->name_ = name;
  r->pixels_ = pixels;
  return r;
}

bool SharedFrameReader::read(Image& out) {
  SharedFrames& h = header(mapping_);
  if ((h.latest.load(std::memory_order_relaxed) & SharedFrames::kFresh) == 0) return false;
  const uint32_t taken = h.latest.exchange(reading_, std::memory_order_acq_rel) & SharedFrames::kIndex;
  if (taken > 2) return false;
  reading_ = taken;
  const Image found{h.images[taken].width, h.images[taken].height, h.images[taken].format,
                    image(mapping_, pixels_, taken)};
  if (uint64_t(found.width) * found.height != pixels_) return false;
  out = found;
  return true;
}

}  // namespace aa::bridge
