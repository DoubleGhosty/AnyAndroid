#pragma once
// The images of a layer, from an application's process to the first one, which composes the display
// (ADR-012 M2a): three of them in a named mapping that both processes keep open. One is the
// writer's, one the reader's, and the third, the latest written, changes hands by an atomic
// exchange, as SurfaceFlinger's buffers do by their fences: neither side waits for the other, no
// image is read while it is written, and a reader that falls behind skips to the latest one.

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace aa::bridge {

// A named mapping and its view, for as long as one side needs it.
class SharedMapping {
 public:
  SharedMapping() = default;
  SharedMapping(const SharedMapping&) = delete;
  SharedMapping& operator=(const SharedMapping&) = delete;
  ~SharedMapping();
  bool create(const std::string& name, size_t bytes);
  bool open(const std::string& name, size_t bytes);
  void* view() const { return view_; }

 private:
  bool map(size_t bytes);
  void* handle_ = nullptr;
  void* view_ = nullptr;
};

class SharedFrameWriter {
 public:
  // For images of `pixels` pixels. Null when Windows refuses the mapping.
  static std::unique_ptr<SharedFrameWriter> create(const std::string& name, size_t pixels);
  const std::string& name() const { return name_; }
  size_t pixels() const { return pixels_; }
  // Writes an image (width x height is pixels()). True when the reader is to be told of it; false
  // when it has been told of an earlier one and not taken it yet: it will find this one instead.
  bool write(const uint32_t* image, uint32_t width, uint32_t height, uint32_t format);

 private:
  std::string name_;
  size_t pixels_ = 0;
  SharedMapping mapping_;
  uint32_t writing_ = 0;
};

class SharedFrameReader {
 public:
  struct Image {
    uint32_t width = 0, height = 0, format = 0;
    const uint32_t* pixels = nullptr;  // in the mapping: until the next read
  };
  static std::unique_ptr<SharedFrameReader> open(const std::string& name, size_t pixels);
  const std::string& name() const { return name_; }
  // The latest image. False when it was already taken, or is not one of pixels() pixels: the
  // writer is an application's process, whose word is checked.
  bool read(Image& out);

 private:
  std::string name_;
  size_t pixels_ = 0;
  SharedMapping mapping_;
  uint32_t reading_ = 2;
};

}  // namespace aa::bridge
