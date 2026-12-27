#pragma once

// What the natives of the animated images (framework_animated_image.cpp) share with those of the
// decoders (framework_images.cpp) and of the canvases (framework_canvas.cpp).
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "framework-bridge/image_animation.h"
#include "framework-bridge/internal.h"
#include "include/core/SkImage.h"
#include "include/core/SkPicture.h"
#include "include/core/SkRefCnt.h"

namespace aa::bridge {

// AnimatedImageDrawable and Movie, registered by register_framework_images.
void register_framework_animated_images(rt::NativeRegistry& r);

// The codec of an ImageDecoder handle; null when the image is not a GIF nor a WebP
// (IllegalStateException for an invalid handle). A drawable that takes its Skia decoder leaves
// the ImageDecoder unable to decode, as HWUI's.
std::shared_ptr<EncodedImage> image_decoder_codec(rt::Runtime& rt, int64_t handle);
// ImageDecoder.cpp's postProcessAndRelease: the PostProcessor drawing into a Java Canvas object;
// the PixelFormat it returns.
int32_t post_process_and_release(rt::Runtime& rt, rt::Handle image_decoder, rt::Handle canvas);
// All the bytes of an InputStream, read through a buffer of its own.
std::vector<uint8_t> read_input_stream(rt::Runtime& rt, rt::Handle stream);

// What `draw` draws, Java code included, into the native Canvas it is given (Canvas::create_canvas
// over an SkPictureRecorder). The handle is that of a Canvas object, which releases it.
sk_sp<SkPicture> record_picture(rt::Runtime& rt, int32_t width, int32_t height,
                                const std::function<void(int64_t canvas)>& draw);
// Whether a Canvas handle is a RecordingCanvas, a RenderNode's display list being recorded.
bool canvas_is_display_list(rt::Runtime& rt, int64_t canvas);
// SkiaCanvas::drawBitmap, the bitmap given as an image; `paint` is a Paint handle or 0.
void draw_canvas_image(rt::Runtime& rt, int64_t canvas, const sk_sp<SkImage>& image, float left, float top,
                       int64_t paint);

}  // namespace aa::bridge
