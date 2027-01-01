#include "common/thread_name.h"

#include <windows.h>

namespace aa {

namespace {

constexpr size_t kLongest = 15;  // TASK_COMM_LEN, less its NUL

// The thread, opened unless it is the calling one; null when there is none.
class Opened {
 public:
  Opened(uint32_t tid, DWORD access)
      : own_(tid != 0 && tid != GetCurrentThreadId()), handle_(own_ ? OpenThread(access, FALSE, tid) : GetCurrentThread()) {}
  ~Opened() {
    if (own_ && handle_) CloseHandle(handle_);
  }
  Opened(const Opened&) = delete;
  Opened& operator=(const Opened&) = delete;
  HANDLE get() const { return handle_; }

 private:
  bool own_;
  HANDLE handle_;
};

}  // namespace

bool set_thread_name(uint32_t tid, std::string_view name) {
  const Opened thread(tid, THREAD_SET_LIMITED_INFORMATION);
  if (!thread.get()) return false;
  std::wstring w;
  for (char c : name.substr(0, kLongest)) {
    if (!c) break;
    w.push_back(wchar_t(static_cast<unsigned char>(c)));
  }
  return SUCCEEDED(SetThreadDescription(thread.get(), w.c_str()));
}

std::string thread_name(uint32_t tid) {
  const Opened thread(tid, THREAD_QUERY_LIMITED_INFORMATION);
  PWSTR w = nullptr;
  if (!thread.get() || FAILED(GetThreadDescription(thread.get(), &w)) || !w) return {};
  std::string name;
  for (const wchar_t* p = w; *p && name.size() < kLongest; ++p) name.push_back(*p < 0x100 ? char(*p) : '?');
  LocalFree(w);
  return name;
}

std::string short_thread_name(std::string_view name) {
  const bool end = name.size() > kLongest && name.find('.') != name.npos && name.find('@') == name.npos;
  return std::string(end ? name.substr(name.size() - kLongest) : name.substr(0, kLongest));
}

}  // namespace aa
