#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <span>
#include <string>

#include "vfs/vfs.h"

// inotify(7) over the Vfs, which sees every change the process makes to its
// files (fs/notify/inotify of Linux, the semantics of its man page): an
// inotify instance is an open file whose watches name paths of the Vfs; the
// Vfs reports each change it makes (Vfs::notify) to every instance.
//
// Events generated: IN_MODIFY (write, pwrite, truncation, open with
// O_TRUNC), IN_ATTRIB (chmod, utimes, unlink of a watched file), IN_CREATE
// (open with O_CREAT of a new name, mkdir, symlink, mknod), IN_DELETE,
// IN_MOVED_FROM and IN_MOVED_TO with a shared cookie, IN_DELETE_SELF,
// IN_MOVE_SELF, IN_IGNORED, IN_Q_OVERFLOW; IN_ISDIR on directories. Not
// generated: IN_ACCESS, IN_OPEN, IN_CLOSE_WRITE, IN_CLOSE_NOWRITE, IN_UNMOUNT,
// and changes made outside the process (other host programs). A watch follows
// its path through renames, as Linux's follows its inode.
namespace aa::vfs {

// Linux's inotify masks (uapi/linux/inotify.h).
enum : uint32_t {
  kInAccess = 0x1, kInModify = 0x2, kInAttrib = 0x4, kInMovedFrom = 0x40, kInMovedTo = 0x80, kInCreate = 0x100,
  kInDelete = 0x200, kInDeleteSelf = 0x400, kInMoveSelf = 0x800, kInAllEvents = 0xfff, kInQOverflow = 0x4000,
  kInIgnored = 0x8000, kInOnlyDir = 0x01000000, kInDontFollow = 0x02000000, kInExclUnlink = 0x04000000,
  kInMaskCreate = 0x10000000, kInMaskAdd = 0x20000000, kInIsDir = 0x40000000, kInOneShot = 0x80000000,
};

class InotifyFile : public OpenFile {
 public:
  // struct inotify_event: wd, mask, cookie, len, then len bytes of name.
  static constexpr size_t kEventSize = 16;
  // fs.inotify.max_queued_events, the default of Linux.
  static constexpr size_t kMaxQueuedEvents = 16384;

  VStat stat() override;
  // The queued events that fit (EINVAL when not even the first one does);
  // EAGAIN when there is none: a read never waits (see Vfs::inotify_init).
  size_t read(uint64_t offset, std::span<uint8_t> out) override;
  size_t write(uint64_t, std::span<const uint8_t>) override { throw VfsError{kEINVAL, "write"}; }
  void truncate(uint64_t) override { throw VfsError{kEINVAL, "ftruncate"}; }
  bool seekable() const override { return false; }

  // inotify_add_watch on `path`, already resolved: the watch of that path
  // again (its mask replaced, or extended with IN_MASK_ADD), else a new one.
  int32_t add_watch(const std::string& path, uint32_t mask);
  void rm_watch(int32_t wd);
  // `event` happened to `subject`: the watches of its directory receive it
  // with the name (fsnotify_parent; not when `inode_only`, as fsnotify_inode),
  // the watches of `subject` itself its self events.
  void event(const std::string& subject, uint32_t event, uint32_t cookie, bool dir, bool inode_only = false);
  // `path` is gone: IN_DELETE_SELF then IN_IGNORED for its watches.
  void removed(const std::string& path);
  // A rename: the watches of `from` and below follow it.
  void moved(const std::string& from, const std::string& to);
  // Events are waiting (poll; may be called without the GIL).
  bool readable();

 protected:
  // The first event is queued (true), the last one read (false); lock_ held.
  virtual void readiness(bool) {}

 private:
  struct Watch {
    std::string path;
    uint32_t mask;
  };
  struct Event {
    int32_t wd;
    uint32_t mask;
    uint32_t cookie;
    std::string name;
  };
  void queue(int32_t wd, uint32_t mask, uint32_t cookie, std::string name);  // lock_ held
  void deliver(std::map<int32_t, Watch>::iterator it, uint32_t mask, uint32_t cookie, std::string name);

  std::mutex lock_;
  std::map<int32_t, Watch> watches_;
  int32_t next_wd_ = 1;
  std::deque<Event> events_;
  uint64_t ino_ = next_ino();
  static uint64_t next_ino();
};

}  // namespace aa::vfs
