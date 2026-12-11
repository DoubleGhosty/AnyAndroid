// android.drm.DrmManagerClient natives (android_drm_DrmManagerClient.cpp) for a device without DRM
// engine: drmserver's DrmManager then answers each call as it does when no plugin handles the
// content (DrmManager.cpp): nothing is handled, the object type is unknown, the original MIME type
// is empty, rights are invalid, conversions do not open, rights cannot be saved or removed.
#include <atomic>

#include "framework-bridge/internal.h"

namespace aa::bridge {

using rt::NativeArgs;
using rt::Runtime;

void register_framework_drm(rt::NativeRegistry& r) {
  const char* c = "Landroid/drm/DrmManagerClient;";
  using S = rt::ApiStatus;
  static std::atomic<int32_t> next_id{1};
  auto none = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  auto null = [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_obj(rt::kNull); };
  constexpr int32_t kErrorUnknown = -2000;  // DrmManagerClient.ERROR_UNKNOWN
  r.bind(c, "_initialize", "()I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(next_id++); }, S::kPartial,
         "pas de moteur DRM (drmserver sans greffon)");
  r.bind(c, "_setListeners", "(ILjava/lang/Object;)V", none);
  r.bind(c, "_release", "(I)V", none);
  r.bind(c, "_installDrmEngine", "(ILjava/lang/String;)V", none);
  r.bind(c, "_canHandle", "(ILjava/lang/String;Ljava/lang/String;)Z", none);
  r.bind(c, "_getDrmObjectType", "(ILjava/lang/String;Ljava/lang/String;)I", none);  // DrmStore.DrmObjectType.UNKNOWN
  r.bind(c, "_getOriginalMimeType", "(ILjava/lang/String;Ljava/io/FileDescriptor;)Ljava/lang/String;",
         [](Runtime& rt, NativeArgs&) -> uint64_t { return rt::ret_obj(rt.new_string_utf8("")); });
  r.bind(c, "_checkRightsStatus", "(ILjava/lang/String;I)I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(1); });  // DrmStore.RightsStatus.RIGHTS_INVALID
  r.bind(c, "_getAllSupportInfo", "(I)[Landroid/drm/DrmSupportInfo;",
         [](Runtime& rt, NativeArgs&) -> uint64_t { return rt::ret_obj(rt.new_array("[Landroid/drm/DrmSupportInfo;", 0)); });
  r.bind(c, "_getConstraints", "(ILjava/lang/String;I)Landroid/content/ContentValues;", null);
  r.bind(c, "_getMetadata", "(ILjava/lang/String;)Landroid/content/ContentValues;", null);
  r.bind(c, "_acquireDrmInfo", "(ILandroid/drm/DrmInfoRequest;)Landroid/drm/DrmInfo;", null);
  r.bind(c, "_processDrmInfo", "(ILandroid/drm/DrmInfo;)Landroid/drm/DrmInfoStatus;", null);
  auto error = [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(kErrorUnknown); };
  r.bind(c, "_saveRights", "(ILandroid/drm/DrmRights;Ljava/lang/String;Ljava/lang/String;)I", error);
  r.bind(c, "_removeRights", "(ILjava/lang/String;)I", error);
  r.bind(c, "_removeAllRights", "(I)I", error);
  r.bind(c, "_openConvertSession", "(ILjava/lang/String;)I", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(-1); });
  r.bind(c, "_convertData", "(II[B)Landroid/drm/DrmConvertedStatus;", null);
  r.bind(c, "_closeConvertSession", "(II)Landroid/drm/DrmConvertedStatus;", null);
}

}  // namespace aa::bridge
