#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <objidl.h>

#include "framework-bridge/bridge.h"

namespace aa::backend {

// The clipboard of Windows as the one of the device (bridge::HostClipboard): text and HTML ("HTML Format"), else files
// (CF_HDROP, without the folders), else a picture ("PNG", or a bitmap made one; written as both). Lines end
// with CR LF on Windows, with LF on Android. A text that a password manager marked (kept out of the history and of the
// cloud) is a sensitive clip, and the reverse. `owner` is the window the clipboard belongs to after a write.

// Another number after each change, never 0.
uint32_t windows_clipboard_sequence();
// nullopt: another program keeps the clipboard.
std::optional<bridge::HostClip> read_windows_clipboard(HWND owner);
// What another program lets the user drag (IDropTarget), read in the same way.
bridge::HostClip read_data_object(IDataObject* data);
// An empty clip empties the clipboard. The sequence after the write, 0 when the clipboard is busy or the picture unreadable.
uint32_t write_windows_clipboard(HWND owner, const bridge::HostClip& clip);

// "HTML Format": a fragment of a page in UTF-8, after the byte offsets of its parts.
std::string html_clipboard_data(std::string_view fragment);
std::optional<std::string> html_clipboard_fragment(std::string_view data);

}  // namespace aa::backend
