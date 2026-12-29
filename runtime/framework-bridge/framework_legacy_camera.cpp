// The natives of android.hardware.Camera (android_hardware_Camera.cpp, android-17.0.0_r1), which are those of the same name
// of aa.host.LegacyCamera: the camera, its streams and its rights are there, as Camera2's (aa.host.CameraDevice).
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "framework-bridge/bridge.h"
#include "framework-bridge/camera_pictures.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::NativeArgs;
using rt::Runtime;

// How many 32-bit words the arguments of a signature take.
uint32_t words_of(std::string_view signature) {
  uint32_t words = 0;
  for (size_t i = 1; i < signature.size() && signature[i] != ')'; ++i, ++words) {
    if (signature[i] == 'J' || signature[i] == 'D') ++words;
    while (signature[i] == '[') ++i;
    if (signature[i] == 'L') i = signature.find(';', i);
  }
  return words;
}

// `name` of the camera is `host` of LegacyCamera, static: an instance's has the Camera before its arguments.
void forward(rt::NativeRegistry& r, const char* name, const std::string& signature, const char* host, bool instance = true) {
  const std::string to = instance ? "(Landroid/hardware/Camera;" + signature.substr(1) : signature;
  r.bind("Landroid/hardware/Camera;", name, signature,
         [host = std::string(host), to, words = words_of(to)](Runtime& rt, NativeArgs& a) -> uint64_t {
           std::vector<uint32_t> args(words);
           for (uint32_t i = 0; i < words; ++i) args[i] = uint32_t(a.i32(i));
           return rt.call_static("Laa/host/LegacyCamera;", host, to, std::move(args));
         });
}

}  // namespace

void register_framework_legacy_camera(rt::NativeRegistry& r) {
  forward(r, "_getNumberOfCameras", "(Landroid/os/Parcel;I)I", "getNumberOfCameras", false);
  forward(r, "_getCameraInfo",
          "(ILandroid/content/res/CameraCompatibilityInfo;Landroid/os/Parcel;ILandroid/hardware/Camera$CameraInfo;)V",
          "getCameraInfo", false);
  forward(r, "native_setup", "(Ljava/lang/Object;ILandroid/content/res/CameraCompatibilityInfo;ZLandroid/os/Parcel;I)I", "setup");
  forward(r, "native_release", "()V", "release");
  forward(r, "setPreviewSurface", "(Landroid/view/Surface;)V", "setPreviewSurface");
  forward(r, "setPreviewTexture", "(Landroid/graphics/SurfaceTexture;)V", "setPreviewTexture");
  forward(r, "setPreviewCallbackSurface", "(Landroid/view/Surface;)V", "setPreviewCallbackSurface");
  forward(r, "startPreview", "()V", "startPreview");
  forward(r, "_stopPreview", "()V", "stopPreview");
  forward(r, "previewEnabled", "()Z", "previewEnabled");
  forward(r, "setHasPreviewCallback", "(ZZ)V", "setHasPreviewCallback");
  forward(r, "_addCallbackBuffer", "([BI)V", "addCallbackBuffer");
  forward(r, "native_autoFocus", "()V", "autoFocus");
  forward(r, "native_cancelAutoFocus", "()V", "cancelAutoFocus");
  forward(r, "native_takePicture", "(I)V", "takePicture");
  forward(r, "native_setParameters", "(Ljava/lang/String;)V", "setParameters");
  forward(r, "native_getParameters", "()Ljava/lang/String;", "getParameters");
  forward(r, "reconnect", "()V", "reconnect");
  forward(r, "lock", "()V", "lock");
  forward(r, "unlock", "()V", "unlock");
  forward(r, "startSmoothZoom", "(I)V", "startSmoothZoom");
  forward(r, "stopSmoothZoom", "()V", "stopSmoothZoom");
  forward(r, "setDisplayOrientation", "(I)V", "setDisplayOrientation");
  forward(r, "_enableShutterSound", "(Z)Z", "enableShutterSound");
  forward(r, "_startFaceDetection", "(I)V", "startFaceDetection");
  forward(r, "_stopFaceDetection", "()V", "stopFaceDetection");
  forward(r, "enableFocusMoveCallback", "(I)V", "enableFocusMoveCallback");
  forward(r, "setAudioRestriction", "(I)V", "setAudioRestriction");
  forward(r, "getAudioRestriction", "()I", "getAudioRestriction");
}

}  // namespace aa::bridge
