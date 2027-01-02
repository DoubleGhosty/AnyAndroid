#pragma once

#include <functional>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <oleidl.h>

#include "framework-bridge/bridge.h"

namespace aa::backend {

// What the user drags from another program of the PC over a window (OLE), on the window's thread, which must have called
// OleInitialize: `step` with the point of the screen, and what is dragged as it enters. It answers whether the window
// takes it there. Until the window is destroyed or `stop_drops`.
using DropStep = std::function<bool(bridge::HostDrag step, POINT at, bridge::HostClip clip)>;
bool accept_drops(HWND window, DropStep step);
// What it registers; the caller releases it.
IDropTarget* make_drop_target(DropStep step);
void stop_drops(HWND window);

}  // namespace aa::backend
