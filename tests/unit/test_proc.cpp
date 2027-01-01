// The threads' names and numbers, and /proc and /sys made from them and from Windows (runtime/vfs).
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <future>
#include <string>
#include <thread>
#include <vector>

#include "common/thread_name.h"
#include "test.h"
#include "vfs/host_threads.h"

using namespace aa;

namespace {

// A thread that lives as long as the object.
class Parked {
 public:
  Parked() : thread_([this] {
      id_.set_value(GetCurrentThreadId());
      end_.get_future().wait();
    }), tid(id_.get_future().get()) {}
  ~Parked() { stop(); }
  void stop() {
    if (!thread_.joinable()) return;
    end_.set_value();
    thread_.join();
  }

 private:
  std::promise<uint32_t> id_;
  std::promise<void> end_;
  std::thread thread_;

 public:
  const uint32_t tid;
};

}  // namespace

TEST(thread_names) {
  Parked other;
  CHECK(set_thread_name(other.tid, "aa-other"));
  CHECK_EQ(thread_name(other.tid), std::string("aa-other"));
  // 15 bytes, whatever they are: a UTF-8 character may be cut, as the kernel does.
  CHECK(set_thread_name(other.tid, "0123456789abcd\xC3\xA9"));
  CHECK_EQ(thread_name(other.tid), std::string("0123456789abcd\xC3"));
  SetThreadDescription(GetCurrentThread(), L"\u4F60-hote");
  CHECK_EQ(thread_name(0), std::string("?-hote"));
  CHECK(set_thread_name(0, "") && thread_name(0).empty());
  CHECK(!set_thread_name(3, "x") && thread_name(3).empty());  // no thread has an odd number
  // art::SetThreadName.
  CHECK_EQ(short_thread_name("com.example.application"), std::string("ple.application"));
  CHECK_EQ(short_thread_name("com.example.app"), std::string("com.example.app"));
  CHECK_EQ(short_thread_name("DefaultDispatcher-worker-1"), std::string("DefaultDispatch"));
  CHECK_EQ(short_thread_name("binder@1.2-service-long"), std::string("binder@1.2-serv"));
}

TEST(thread_numbers) {
  uint32_t ended = 0;
  {
    Parked other;
    const std::vector<uint32_t> ids = vfs::thread_ids();
    CHECK(std::is_sorted(ids.begin(), ids.end()));
    CHECK(std::count(ids.begin(), ids.end(), other.tid) == 1 && std::count(ids.begin(), ids.end(), GetCurrentThreadId()) == 1);
    CHECK(vfs::is_own_thread(other.tid) && vfs::is_own_thread(GetCurrentThreadId()));
    // One that has ended while a handle to it is still open.
    const HANDLE handle = OpenThread(SYNCHRONIZE, FALSE, ended = other.tid);
    other.stop();
    CHECK(!vfs::is_own_thread(ended));
    const std::vector<uint32_t> after = vfs::thread_ids();
    CHECK(std::count(after.begin(), after.end(), ended) == 0);
    CloseHandle(handle);
  }
  CHECK(!vfs::is_own_thread(0) && !vfs::is_own_thread(3));
  CHECK(vfs::is_own_thread(vfs::leader_thread()));
}
