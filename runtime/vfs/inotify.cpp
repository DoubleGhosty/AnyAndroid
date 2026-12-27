#include "vfs/inotify.h"

#include <atomic>
#include <cstring>
#include <utility>
#include <vector>

namespace aa::vfs {

namespace {

std::string parent_of(const std::string& path) {
  size_t slash = path.find_last_of('/');
  return slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
}

std::string name_of(const std::string& path) {
  size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

bool under(const std::string& path, const std::string& dir) {
  return path.size() > dir.size() && path.compare(0, dir.size(), dir) == 0 && (dir == "/" || path[dir.size()] == '/');
}

// round_event_name_len: the name and its terminating zero, padded with zeros
// to a multiple of the event header.
size_t padded_name_length(const std::string& name) {
  if (name.empty()) return 0;
  return (name.size() + 1 + InotifyFile::kEventSize - 1) / InotifyFile::kEventSize * InotifyFile::kEventSize;
}

}  // namespace

uint64_t InotifyFile::next_ino() {
  static std::atomic<uint64_t> counter{200000};
  return ++counter;
}

VStat InotifyFile::stat() {
  VStat st;
  st.type = NodeType::kFifo;  // an anonymous inode, not seekable
  st.mode = 0600;
  st.ino = ino_;
  return st;
}

bool InotifyFile::readable() {
  std::lock_guard<std::mutex> guard(lock_);
  return !events_.empty();
}

// inotify_read and copy_event_to_user.
size_t InotifyFile::read(uint64_t, std::span<uint8_t> out) {
  std::lock_guard<std::mutex> guard(lock_);
  if (events_.empty()) throw VfsError{kEAGAIN, "inotify"};
  size_t done = 0;
  while (!events_.empty()) {
    const Event& e = events_.front();
    size_t len = padded_name_length(e.name);
    if (done + kEventSize + len > out.size()) {
      if (done == 0) throw VfsError{kEINVAL, "inotify"};
      break;
    }
    uint8_t* p = out.data() + done;
    uint32_t header[4] = {uint32_t(e.wd), e.mask, e.cookie, uint32_t(len)};
    std::memcpy(p, header, kEventSize);
    std::memset(p + kEventSize, 0, len);
    std::memcpy(p + kEventSize, e.name.data(), e.name.size());
    done += kEventSize + len;
    events_.pop_front();
  }
  if (events_.empty()) readiness(false);
  return done;
}

// fsnotify_add_event with inotify_merge: an event identical to the last one
// queued is dropped; past max_queued_events, a single IN_Q_OVERFLOW (wd -1).
void InotifyFile::queue(int32_t wd, uint32_t mask, uint32_t cookie, std::string name) {
  if (!events_.empty()) {
    const Event& last = events_.back();
    if (last.wd == wd && last.mask == mask && last.cookie == cookie && last.name == name) return;
  }
  if (events_.size() >= kMaxQueuedEvents) {
    if (events_.back().mask != kInQOverflow) events_.push_back(Event{-1, kInQOverflow, 0, {}});
    return;
  }
  events_.push_back(Event{wd, mask, cookie, std::move(name)});
  if (events_.size() == 1) readiness(true);
}

// An event for one watch, if its mask asks for it; IN_ONESHOT removes the
// watch after its first event (then IN_IGNORED).
void InotifyFile::deliver(std::map<int32_t, Watch>::iterator it, uint32_t mask, uint32_t cookie, std::string name) {
  if (!(it->second.mask & mask & kInAllEvents)) return;
  int32_t wd = it->first;
  queue(wd, mask, cookie, std::move(name));
  if (it->second.mask & kInOneShot) {
    watches_.erase(it);
    queue(wd, kInIgnored, 0, {});
  }
}

int32_t InotifyFile::add_watch(const std::string& path, uint32_t mask) {
  // inotify_update_existing_watch and inotify_new_watch.
  if (!(mask & kInAllEvents)) throw VfsError{kEINVAL, path};
  if ((mask & kInMaskAdd) && (mask & kInMaskCreate)) throw VfsError{kEINVAL, path};
  std::lock_guard<std::mutex> guard(lock_);
  for (auto& [wd, w] : watches_) {
    if (w.path != path) continue;
    if (mask & kInMaskCreate) throw VfsError{kEEXIST, path};
    uint32_t kept = mask & ~(kInMaskAdd | kInMaskCreate | kInOnlyDir | kInDontFollow);
    w.mask = (mask & kInMaskAdd) ? (w.mask | kept) : kept;
    return wd;
  }
  int32_t wd = next_wd_++;
  watches_[wd] = Watch{path, mask & ~(kInMaskAdd | kInMaskCreate | kInOnlyDir | kInDontFollow)};
  return wd;
}

void InotifyFile::rm_watch(int32_t wd) {
  std::lock_guard<std::mutex> guard(lock_);
  auto it = watches_.find(wd);
  if (it == watches_.end()) throw VfsError{kEINVAL, "inotify_rm_watch"};
  watches_.erase(it);
  queue(wd, kInIgnored, 0, {});
}

void InotifyFile::event(const std::string& subject, uint32_t event, uint32_t cookie, bool dir, bool inode_only) {
  std::lock_guard<std::mutex> guard(lock_);
  if (watches_.empty()) return;
  uint32_t flag = dir ? uint32_t(kInIsDir) : 0u;
  std::string parent = parent_of(subject);
  std::vector<int32_t> matched;
  for (auto& [wd, w] : watches_) {
    if (!inode_only && w.path == parent && subject != "/") matched.push_back(wd);
  }
  for (int32_t wd : matched) {
    auto it = watches_.find(wd);
    if (it != watches_.end()) deliver(it, event | flag, cookie, name_of(subject));
  }
  // The inode's own watches: changes of its content or attributes, its move.
  if (event == kInModify || event == kInAttrib || event == kInMoveSelf) {
    matched.clear();
    for (auto& [wd, w] : watches_) {
      if (w.path == subject) matched.push_back(wd);
    }
    for (int32_t wd : matched) {
      auto it = watches_.find(wd);
      if (it != watches_.end()) deliver(it, event | flag, 0, {});
    }
  }
}

void InotifyFile::removed(const std::string& path) {
  std::lock_guard<std::mutex> guard(lock_);
  for (auto it = watches_.begin(); it != watches_.end();) {
    if (it->second.path != path) {
      ++it;
      continue;
    }
    int32_t wd = it->first;
    if (it->second.mask & kInDeleteSelf) queue(wd, kInDeleteSelf, 0, {});
    it = watches_.erase(it);
    queue(wd, kInIgnored, 0, {});
  }
}

void InotifyFile::moved(const std::string& from, const std::string& to) {
  std::lock_guard<std::mutex> guard(lock_);
  for (auto& [wd, w] : watches_) {
    if (w.path == from) {
      w.path = to;
    } else if (under(w.path, from)) {
      w.path = to + w.path.substr(from.size());
    }
  }
}

}  // namespace aa::vfs
