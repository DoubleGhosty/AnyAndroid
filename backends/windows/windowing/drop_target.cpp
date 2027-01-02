#include "windows/windowing/drop_target.h"

#include <atomic>
#include <utility>

#include "windows/windowing/windows_clipboard.h"

namespace aa::backend {

namespace {

class DropTarget final : public IDropTarget {
 public:
  explicit DropTarget(DropStep step) : step_(std::move(step)) {}
  virtual ~DropTarget() = default;

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (!IsEqualIID(iid, IID_IUnknown) && !IsEqualIID(iid, IID_IDropTarget)) {
      *out = nullptr;
      return E_NOINTERFACE;
    }
    *out = static_cast<IDropTarget*>(this);
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG left = --references_;
    if (left == 0) delete this;
    return left;
  }

  HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data, DWORD, POINTL at, DWORD* effect) override {
    bridge::HostClip clip = read_data_object(data);
    readable_ = !clip.text.empty() || !clip.files.empty();
    return answer(readable_ && step_(bridge::HostDrag::kEnter, {at.x, at.y}, std::move(clip)), effect);
  }
  HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL at, DWORD* effect) override {
    return answer(readable_ && step_(bridge::HostDrag::kMove, {at.x, at.y}, {}), effect);
  }
  HRESULT STDMETHODCALLTYPE DragLeave() override {
    if (readable_) step_(bridge::HostDrag::kLeave, {}, {});
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Drop(IDataObject*, DWORD, POINTL at, DWORD* effect) override {
    return answer(readable_ && step_(bridge::HostDrag::kDrop, {at.x, at.y}, {}), effect);
  }

 private:
  // A copy: the files stay where they are.
  static HRESULT answer(bool taken, DWORD* effect) {
    *effect = taken ? *effect & DROPEFFECT_COPY : DROPEFFECT_NONE;
    return S_OK;
  }

  DropStep step_;
  bool readable_ = false;
  std::atomic<ULONG> references_{1};
};

}  // namespace

IDropTarget* make_drop_target(DropStep step) { return new DropTarget(std::move(step)); }

bool accept_drops(HWND window, DropStep step) {
  IDropTarget* target = make_drop_target(std::move(step));
  const bool done = SUCCEEDED(RegisterDragDrop(window, target));
  target->Release();
  return done;
}

void stop_drops(HWND window) { RevokeDragDrop(window); }

}  // namespace aa::backend
