// Processes of an application (ADR-011): each android:process is a Windows process running
// anyandroid.exe in child mode, linked to the parent (the first process, also system_server) by
// a duplex named pipe. Binder transactions cross that link as the binder driver carries them.
//
// A frame: uint32 length (of what follows), uint8 type, payload. A transaction: its id, sender
// (pid, uid), target (pid of the process that owns the node, node id), code, flags, chain (the
// thread that started the chain of nested calls), the Parcel's bytes (libbinder's layout) and its
// objects (offset, owner pid, node id). A reply: the same id, its destination, a status, the
// reply Parcel. Between two children, the parent relays.
//
// Each process exports the local binders it sends (nodes, by id; the parent's node 0 is its
// service manager) and represents a remote one by a BinderProxy (BinderProxy.getInstance, keyed by
// owner and id, so a remote binder has one proxy). Incoming transactions run on a pool of Java
// threads "binder:<pid>_N" (Binder.execTransact), at most 15 as libbinder's; one that belongs to
// the chain of a thread of this process waiting for a reply runs on that thread instead
// (IPCThreadState::waitForResponse), so a callback finds the locks its caller holds. Oneway
// transactions to one node run in order, one at a time (the node's async queue). The end of a
// link is the death of the process at its other end: its proxies' death recipients are called
// (BinderProxy.sendDeathNotice), the calls waiting for it fail (DeadObjectException). The parent
// alone sees a child end: it tells the others (kPeer), whose calls and proxies it relays.
#include <windows.h>

#include <atomic>
#include <charconv>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "common/log.h"
#include "common/text.h"
#include "framework-bridge/bridge.h"
#include "framework-bridge/internal.h"
#include "vfs/vfs.h"

namespace aa::bridge {
namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

enum FrameType : uint8_t { kHello = 1, kIdentity = 2, kExit = 4, kTransaction = 5, kReply = 6, kSurface = 7, kInput = 8, kPeer = 9, kShareData = 10 };
enum Status : int32_t { kOk = 0, kUnknownTransaction = 1, kDeadObject = 2, kFailed = 3 };
constexpr uint32_t kFlagOneway = 1;                    // IBinder.FLAG_ONEWAY
constexpr uint32_t kPingTransaction = 0x5f504e47;      // '_PNG'
constexpr uint32_t kInterfaceTransaction = 0x5f4e5446; // '_NTF'
constexpr int kMaxPoolThreads = 15;                    // libbinder's default

// --- Frames on a pipe ---------------------------------------------------------------------------

// Pipes are opened for overlapped I/O on both ends: on a synchronous handle, Windows serializes
// every operation, and the reader thread's pending read would block each write.
bool overlapped_io(HANDLE h, bool write, void* p, DWORD n, DWORD& done) {
  thread_local HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);  // the thread's life
  OVERLAPPED ov{};
  ov.hEvent = event;
  ResetEvent(event);
  BOOL ok = write ? WriteFile(h, p, n, nullptr, &ov) : ReadFile(h, p, n, nullptr, &ov);
  if (!ok && GetLastError() != ERROR_IO_PENDING) return false;
  return GetOverlappedResult(h, &ov, &done, TRUE) != 0;
}

bool write_all(HANDLE h, const void* data, size_t n) {
  auto* p = static_cast<uint8_t*>(const_cast<void*>(data));
  while (n > 0) {
    DWORD done = 0;
    if (!overlapped_io(h, true, p, DWORD(n), done) || done == 0) return false;
    p += done;
    n -= done;
  }
  return true;
}

bool read_all(HANDLE h, void* data, size_t n) {
  auto* p = static_cast<uint8_t*>(data);
  while (n > 0) {
    DWORD done = 0;
    if (!overlapped_io(h, false, p, DWORD(n), done) || done == 0) return false;
    p += done;
    n -= done;
  }
  return true;
}

bool write_frame(HANDLE h, uint8_t type, const std::string& payload) {
  uint32_t len = uint32_t(payload.size() + 1);
  std::string buf(4 + len, '\0');
  std::memcpy(buf.data(), &len, 4);
  buf[4] = char(type);
  std::memcpy(buf.data() + 5, payload.data(), payload.size());
  return write_all(h, buf.data(), buf.size());
}

bool read_frame(HANDLE h, uint8_t& type, std::string& payload) {
  uint32_t len = 0;
  if (!read_all(h, &len, 4) || len == 0 || len > 0x7fffffffu) return false;
  std::string buf(len, '\0');
  if (!read_all(h, buf.data(), len)) return false;
  type = uint8_t(buf[0]);
  payload = buf.substr(1);
  return true;
}

// --- Messages -----------------------------------------------------------------------------------

struct WireObject {
  uint32_t offset = 0;
  uint8_t kind = 0;    // 0: binder, 1: file descriptor
  uint32_t owner = 0;  // binder: pid of the process whose node it is
  uint32_t id = 0;
  std::string fd;     // descriptor: what it opens in the receiver ("asm:<mapping>", "file:<flags>:<offset>:<path>")
};

struct Message {
  uint64_t txn = 0;
  uint32_t sender_pid = 0;
  int32_t sender_uid = 0;
  uint32_t target_pid = 0;  // transaction: the node's process; reply: its destination
  uint32_t target_id = 0;
  uint32_t code = 0;
  uint32_t flags = 0;
  uint64_t chain = 0;
  int32_t status = kOk;
  std::vector<uint8_t> data;
  std::vector<WireObject> objects;
};

template <typename T>
void put(std::string& out, T v) {
  out.append(reinterpret_cast<const char*>(&v), sizeof(T));
}

template <typename T>
bool get(const std::string& in, size_t& pos, T& v) {
  if (pos + sizeof(T) > in.size()) return false;
  std::memcpy(&v, in.data() + pos, sizeof(T));
  pos += sizeof(T);
  return true;
}

std::string encode(const Message& m) {
  std::string out;
  put(out, m.txn);
  put(out, m.sender_pid);
  put(out, m.sender_uid);
  put(out, m.target_pid);
  put(out, m.target_id);
  put(out, m.code);
  put(out, m.flags);
  put(out, m.chain);
  put(out, m.status);
  put(out, uint32_t(m.data.size()));
  out.append(reinterpret_cast<const char*>(m.data.data()), m.data.size());
  put(out, uint32_t(m.objects.size()));
  for (const WireObject& o : m.objects) {
    put(out, o.offset);
    put(out, o.kind);
    put(out, o.owner);
    put(out, o.id);
    put(out, uint32_t(o.fd.size()));
    out.append(o.fd);
  }
  return out;
}

bool decode(const std::string& in, Message& m) {
  size_t pos = 0;
  uint32_t n = 0;
  if (!get(in, pos, m.txn) || !get(in, pos, m.sender_pid) || !get(in, pos, m.sender_uid) ||
      !get(in, pos, m.target_pid) || !get(in, pos, m.target_id) || !get(in, pos, m.code) ||
      !get(in, pos, m.flags) || !get(in, pos, m.chain) || !get(in, pos, m.status) || !get(in, pos, n) ||
      pos + n > in.size()) {
    return false;
  }
  m.data.assign(in.begin() + long(pos), in.begin() + long(pos + n));
  pos += n;
  if (!get(in, pos, n) || n > (in.size() - pos) / 17) return false;
  m.objects.resize(n);
  for (WireObject& o : m.objects) {
    uint32_t len = 0;
    if (!get(in, pos, o.offset) || !get(in, pos, o.kind) || !get(in, pos, o.owner) || !get(in, pos, o.id) ||
        !get(in, pos, len) || pos + len > in.size()) {
      return false;
    }
    o.fd.assign(in, pos, len);
    pos += len;
  }
  return true;
}

// --- State of this process ------------------------------------------------------------------------

struct Link {
  std::string name;
  DWORD peer = 0;
  HANDLE pipe = nullptr;
  HANDLE process = nullptr;  // a child's, in the parent
  std::mutex write;
  std::atomic<bool> dead{false};
};

// A thread of this process waiting for the reply to a transaction it sent.
struct Waiter {
  uint64_t txn = 0;
  DWORD peer = 0;      // the other end of the link it left by
  uint32_t owner = 0;  // the process it is for (behind the parent, between two children)
  uint32_t tid = 0;
  bool done = false;
  Message reply;
  std::deque<Message> inbox;  // transactions of its chain, run by this thread meanwhile
};

struct ProxyData {
  uint32_t owner = 0;
  uint32_t id = 0;
  std::unique_ptr<rt::GlobalRef> self;  // while death recipients are linked
  std::vector<std::unique_ptr<rt::GlobalRef>> recipients;
};

// Work for the pool: a transaction, the death notices of a proxy, or a child process's death
// (reported to aa.host.Processes.died).
struct Work {
  Message message;
  int64_t dead_proxy = 0;
  uint32_t dead_process = 0;
};

struct State {
  std::mutex lock;
  std::condition_variable cv;
  std::map<DWORD, std::shared_ptr<Link>> links;  // by the pid at their other end
  DWORD parent = 0;                              // in a child: the parent's pid
  std::set<uint32_t> gone;                       // in a child: the others that ended (kPeer)
  HANDLE parent_pipe = INVALID_HANDLE_VALUE;     // in a prepared process: already open (await_identity)
  std::atomic<uint64_t> next_txn{1};
  std::map<uint64_t, Waiter*> pending;
  std::map<uint32_t, std::vector<Waiter*>> waiting;  // by thread id, innermost last
  std::deque<Work> pool;
  std::set<uint32_t> async_busy;  // nodes running a oneway transaction
  int pool_total = 0;
  int pool_idle = 0;
  bool exit_requested = false;
  // Nodes and proxies: touched under the runtime's lock too (GlobalRef).
  std::map<uint32_t, std::unique_ptr<rt::GlobalRef>> nodes;
  std::map<Handle, uint32_t> node_ids;
  uint32_t next_node = 1;
  std::map<int64_t, ProxyData> proxies;
  int64_t next_proxy = 1;
};

State& state() {
  static auto* s = new State;  // never destroyed: reader threads outlive main
  return *s;
}

DWORD self_pid() { return GetCurrentProcessId(); }

// A child's pipe: this, the pid of the process that started it, "-" and a number (create_process).
constexpr std::string_view kPipePrefix = "\\\\.\\pipe\\anyandroid-";
bool is_child() { return !libcore_config().binder_pipe.empty(); }

// The identity of the transaction the current thread executes.
thread_local int32_t t_remote_uid = -1;
thread_local int32_t t_remote_pid = -1;
thread_local uint64_t t_chain = 0;
thread_local bool t_pool_thread = false;

std::shared_ptr<Link> link_to(DWORD pid) {
  State& s = state();
  std::lock_guard<std::mutex> guard(s.lock);
  auto it = s.links.find(pid);
  if (it != s.links.end()) return it->second;
  if (s.parent != 0) {  // a child reaches every other process through its parent
    auto p = s.links.find(s.parent);
    if (p != s.links.end()) return p->second;
  }
  return nullptr;
}

bool send(DWORD to, uint8_t type, const Message& m) {
  std::shared_ptr<Link> l = link_to(to);
  if (!l || l->dead) return false;
  std::string payload = encode(m);
  std::lock_guard<std::mutex> guard(l->write);
  return write_frame(l->pipe, type, payload);
}

}  // namespace

// A child's message for the compositor of the first process, in order with its transactions.
bool surface_send_to_parent(const std::string& payload) {
  State& s = state();
  std::shared_ptr<Link> l;
  {
    std::lock_guard<std::mutex> guard(s.lock);
    if (s.parent == 0) return false;
    auto it = s.links.find(s.parent);
    if (it == s.links.end()) return false;
    l = it->second;
  }
  if (!l || l->dead) return false;
  std::lock_guard<std::mutex> guard(l->write);
  return write_frame(l->pipe, kSurface, payload);
}

// An input message for a process linked to this one (pid 0: the parent).
bool input_send(uint32_t pid, const std::string& payload) {
  State& s = state();
  std::shared_ptr<Link> l;
  {
    std::lock_guard<std::mutex> guard(s.lock);
    DWORD to = pid != 0 ? DWORD(pid) : s.parent;
    auto it = s.links.find(to);
    if (it == s.links.end()) return false;
    l = it->second;
  }
  if (!l || l->dead) return false;
  std::lock_guard<std::mutex> guard(l->write);
  return write_frame(l->pipe, kInput, payload);
}

namespace {

void reply_status(const Message& t, int32_t status) {
  if (t.flags & kFlagOneway) return;
  Message r;
  r.txn = t.txn;
  r.sender_pid = self_pid();
  r.target_pid = t.sender_pid;
  r.status = status;
  send(t.sender_pid, kReply, r);
}

// An incoming transaction of this process: to the thread waiting in its chain, else the pool.
void dispatch(Message m) {
  State& s = state();
  std::lock_guard<std::mutex> guard(s.lock);
  if (!(m.flags & kFlagOneway) && uint32_t(m.chain >> 32) == self_pid()) {
    auto it = s.waiting.find(uint32_t(m.chain));
    if (it != s.waiting.end() && !it->second.empty()) {
      it->second.back()->inbox.push_back(std::move(m));
      s.cv.notify_all();
      return;
    }
  }
  s.pool.push_back(Work{std::move(m), 0});
  s.cv.notify_all();
}

// kPeer, to every child but `pid`: that process ended, or (a pid Windows gives again) is a new one.
void tell_children(DWORD pid, bool alive) {
  State& s = state();
  std::vector<std::shared_ptr<Link>> children;
  {
    std::lock_guard<std::mutex> guard(s.lock);
    for (const auto& [peer, link] : s.links) {
      if (peer != pid && link->process && !link->dead) children.push_back(link);
    }
  }
  std::string payload(5, char(alive));
  const uint32_t id = pid;
  std::memcpy(payload.data(), &id, 4);
  for (const std::shared_ptr<Link>& child : children) {
    std::lock_guard<std::mutex> guard(child->write);
    write_frame(child->pipe, kPeer, payload);
  }
}

// In a child: what the parent says of another one. The replies of that process came before, by the same link.
void peer_changed(const std::string& payload) {
  if (payload.size() != 5) return;
  uint32_t pid;
  std::memcpy(&pid, payload.data(), 4);
  State& s = state();
  std::lock_guard<std::mutex> guard(s.lock);
  if (payload[4]) {
    s.gone.erase(pid);
    return;
  }
  s.gone.insert(pid);
  for (auto& [txn, w] : s.pending) {
    if (!w->done && w->owner == pid) {
      w->done = true;
      w->reply.status = kDeadObject;
    }
  }
  for (auto& [nd, p] : s.proxies) {
    if (p.owner == pid && !p.recipients.empty()) s.pool.push_back(Work{Message{}, nd});
  }
  s.cv.notify_all();
}

void on_link_death(const std::shared_ptr<Link>& l) {
  State& s = state();
  std::lock_guard<std::mutex> guard(s.lock);
  if (l->dead.exchange(true)) return;
  bool parent_gone = l->peer == s.parent;
  for (auto& [txn, w] : s.pending) {
    if (!w->done && (w->peer == l->peer || parent_gone || l->peer == w->peer)) {
      w->done = true;
      w->reply.status = kDeadObject;
    }
  }
  // Proxies of the dead process (in a child, every remote binder goes through the parent).
  for (auto& [nd, p] : s.proxies) {
    if ((p.owner == l->peer || (parent_gone && p.owner != self_pid())) && !p.recipients.empty()) {
      s.pool.push_back(Work{Message{}, nd});
    }
  }
  if (parent_gone) s.exit_requested = true;
  else if (l->process) s.pool.push_back(Work{Message{}, 0, uint32_t(l->peer)});
  s.cv.notify_all();
}

// A child process ends as a killed one does: at once, its output flushed.
[[noreturn]] void end_child(UINT code) {
  std::fflush(stdout);
  std::fflush(stderr);
  ExitProcess(code);
}

void reader(std::shared_ptr<Link> l) {
  uint8_t type = 0;
  std::string payload;
  while (read_frame(l->pipe, type, payload)) {
    if (type == kExit) end_child(0);
    if (type == kSurface) {  // a child's layers, for the compositor (ADR-012 M2a)
      surface_message(uint32_t(l->peer), payload);
      continue;
    }
    if (type == kInput) {  // input events and their fate (ADR-012 M2b)
      input_message(uint32_t(l->peer), payload);
      continue;
    }
    if (type == kPeer) {
      peer_changed(payload);
      continue;
    }
    if (type == kShareData) {  // from system_server: a package installed since this process began has its uid
      if (l->peer == state().parent) libcore_vfs().mount_shared_user_data(payload);
      continue;
    }
    Message m;
    if ((type != kTransaction && type != kReply) || !decode(payload, m)) continue;
    if (m.target_pid != self_pid()) {  // the parent relays between children
      if (!send(m.target_pid, type, m) && type == kTransaction) reply_status(m, kDeadObject);
      continue;
    }
    if (type == kTransaction) {
      dispatch(std::move(m));
    } else {
      State& s = state();
      std::lock_guard<std::mutex> guard(s.lock);
      auto it = s.pending.find(m.txn);
      if (it != s.pending.end()) {
        it->second->reply = std::move(m);
        it->second->done = true;
        s.cv.notify_all();
      }
    }
  }
  // How it ended, as Zygote tells it ("Process 123 exited due to signal 11"): nothing else may say why a process is gone.
  std::string end;
  if (DWORD code = 0; l->process && WaitForSingleObject(l->process, 500) == WAIT_OBJECT_0 && GetExitCodeProcess(l->process, &code) && code) {
    char text[32];
    std::snprintf(text, sizeof text, ", code 0x%lX", code);
    end = text;
  }
  log::info("process", "lien avec " + l->name + " (pid " + std::to_string(l->peer) + ") fermé" + end);
  if (is_child()) end_child(0);  // system_server is gone: so is every application process
  surface_child_died(uint32_t(l->peer));
  input_peer_died(uint32_t(l->peer));
  on_link_death(l);
  tell_children(l->peer, false);
}

void add_link(const std::shared_ptr<Link>& l) {
  bool again;
  {
    std::lock_guard<std::mutex> guard(state().lock);
    std::shared_ptr<Link>& known = state().links[l->peer];
    again = known != nullptr;
    known = l;
  }
  if (again) tell_children(l->peer, true);
  std::thread(reader, l).detach();
}

// --- Binders in a Parcel ------------------------------------------------------------------------

int64_t long_field(Runtime& rt, Handle h, const char* name) {
  rt::Object& o = rt.nonnull(h, name);
  rt::Field* f = find_field(o.klass, name, "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/IllegalStateException;", std::string("champ absent : ") + name);
  return int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
}

bool is_proxy(Runtime& rt, Handle h) {
  rt::Class* proxy = rt.find_class("Landroid/os/BinderProxy;");
  rt::Object& o = rt.nonnull(h, "IBinder");
  return rt.is_assignable(o.klass, proxy);
}

// The local binder of node `id` (the parent's node 0: its service manager).
Handle node(Runtime& rt, uint32_t id) {
  State& s = state();
  {
    std::lock_guard<std::mutex> guard(s.lock);
    auto it = s.nodes.find(id);
    if (it != s.nodes.end()) return it->second->get();
  }
  if (id == 0 && !is_child()) {
    Handle sm = host_service_manager(rt);
    std::lock_guard<std::mutex> guard(s.lock);
    s.nodes[0] = std::make_unique<rt::GlobalRef>(rt, sm);
    s.node_ids[sm] = 0;
    return sm;
  }
  return kNull;
}

WireObject wire_object(Runtime& rt, uint32_t offset, Handle binder) {
  State& s = state();
  if (is_proxy(rt, binder)) {
    int64_t nd = long_field(rt, binder, "mNativeData");
    std::lock_guard<std::mutex> guard(s.lock);
    auto it = s.proxies.find(nd);
    if (it == s.proxies.end()) rt.throw_new("Ljava/lang/IllegalStateException;", "BinderProxy inconnu");
    return {offset, 0, it->second.owner, it->second.id, {}};
  }
  if (!is_child()) node(rt, 0);  // the service manager keeps its id
  std::lock_guard<std::mutex> guard(s.lock);
  auto it = s.node_ids.find(binder);
  uint32_t id;
  if (it != s.node_ids.end()) {
    id = it->second;
  } else {
    id = s.next_node++;
    s.nodes[id] = std::make_unique<rt::GlobalRef>(rt, binder);
    s.node_ids[binder] = id;
  }
  return {offset, 0, self_pid(), id, {}};
}

// A descriptor for another process: what it names, so that the receiver opens the same thing.
// Here, a region of ApplicationSharedMemory (a named file mapping); ordinary files and sockets
// come later (ADR-011 P4).
// A descriptor for another process. Its shared memory region travels by name. A regular file
// without a Windows handle (a file of the image, which every process sees) is opened again
// there, with the same path, status flags and offset (Binder passes the open file itself: here
// the two offsets are
// separate from then on). A socket or a pipe end (loopback sockets here) is duplicated for the
// process `target` (WSADuplicateSocketW): both share it, as on Android. Devices are not carried.
WireObject wire_fd(Runtime& rt, uint32_t offset, int32_t fd, uint32_t target) {
  std::string region = appmem_region_name(fd);
  if (!region.empty()) return {offset, 1, 0, 0, "asm:" + region};
  std::string socket = net_socket_export(fd, target);
  if (!socket.empty()) return {offset, 1, 0, 0, socket};
  // Shared memory (ashmem, memfd, SharedMemory): its section duplicated into the destination,
  // with its size and protection mask, so that both map the same memory.
  try {
    std::shared_ptr<vfs::OpenFile> file = libcore_vfs().open_file(fd);
    if (file && file->host_section()) {
      HANDLE process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, target);
      HANDLE copy = nullptr;
      bool ok = process && DuplicateHandle(GetCurrentProcess(), static_cast<HANDLE>(file->host_section()), process, &copy,
                                           0, FALSE, DUPLICATE_SAME_ACCESS);
      if (process) CloseHandle(process);
      if (ok) {
        return {offset, 1, 0, 0,
                "shm:" + std::to_string(uint64_t(reinterpret_cast<uintptr_t>(copy))) + ":" +
                    std::to_string(file->stat().size) + ":" + std::to_string(file->prot_mask())};
      }
    }
  } catch (const vfs::VfsError&) {
  }
  // A file of the host's sandbox: its Windows handle duplicated into the destination process,
  // which may not see the path (another package's private data, ADR-012): the open file itself
  // travels, as Binder passes it. Each side then keeps its own offset.
  try {
    vfs::Vfs& v = libcore_vfs();
    std::shared_ptr<vfs::OpenFile> file = v.open_file(fd);
    if (file && file->host_handle()) {
      HANDLE process = OpenProcess(PROCESS_DUP_HANDLE, FALSE, target);
      HANDLE copy = nullptr;
      bool ok = process && DuplicateHandle(GetCurrentProcess(), static_cast<HANDLE>(file->host_handle()), process, &copy,
                                           0, FALSE, DUPLICATE_SAME_ACCESS);
      if (process) CloseHandle(process);
      if (ok) {
        int32_t flags = v.open_flags(fd);
        int64_t pos = v.lseek(fd, 0, 1 /* SEEK_CUR */);
        return {offset, 1, 0, 0,
                "handle:" + std::to_string(uint64_t(reinterpret_cast<uintptr_t>(copy))) + ":" +
                    std::string(file->host_readable() ? "r" : "-") + (file->host_writable() ? "w" : "-") + ":" +
                    std::to_string(flags) + ":" + std::to_string(pos) + ":" + v.fd_path(fd)};
      }
    }
  } catch (const vfs::VfsError&) {
  }
  try {
    vfs::Vfs& v = libcore_vfs();
    std::string path = v.fd_path(fd);
    if (!path.empty() && path[0] == '/' && v.fstat(fd).type == vfs::NodeType::kFile) {
      int32_t flags = v.open_flags(fd) & ~(vfs::kO_CREAT | vfs::kO_EXCL | vfs::kO_TRUNC);
      int64_t pos = v.lseek(fd, 0, 1 /* SEEK_CUR */);
      return {offset, 1, 0, 0, "file:" + std::to_string(flags) + ":" + std::to_string(pos) + ":" + path};
    }
  } catch (const vfs::VfsError&) {
  }
  rt.throw_new("Ljava/lang/IllegalArgumentException;",
               "[AnyAndroid] descripteur " + std::to_string(fd) + " non transportable vers un autre processus (ADR-011 P4)");
}

// The descriptor `spec` names in this process (wire_fd), -1 if it cannot be opened.
int32_t open_wire_fd(Runtime& rt, const std::string& spec) {
  if (spec.rfind("asm:", 0) == 0) return appmem_attach_region(rt, spec.substr(4), false);
  if (spec.rfind("sock:", 0) == 0) return net_socket_import(spec);
  if (spec.rfind("shm:", 0) == 0) {
    // "shm:<section>:<size>:<prot mask>", the section already ours (wire_fd).
    size_t a = spec.find(':', 4), b = a == std::string::npos ? a : spec.find(':', a + 1);
    if (b == std::string::npos) return -1;
    try {
      HANDLE h = reinterpret_cast<HANDLE>(uintptr_t(std::stoull(spec.substr(4, a - 4))));
      uint64_t size = std::stoull(spec.substr(a + 1, b - a - 1));
      int32_t mask = std::stoi(spec.substr(b + 1));
      return libcore_vfs().install(vfs::wrap_shared_memory(h, size, mask), vfs::kO_RDWR, "/dev/ashmem");
    } catch (const vfs::VfsError&) {
      return -1;
    } catch (const std::exception&) {  // std::stoull, std::stoi
      return -1;
    }
  }
  if (spec.rfind("handle:", 0) == 0) {
    // "handle:<value>:<rw>:<flags>:<offset>:<path>", the handle already ours (wire_fd).
    size_t a = spec.find(':', 7), b = a == std::string::npos ? a : spec.find(':', a + 1);
    size_t c = b == std::string::npos ? b : spec.find(':', b + 1);
    size_t d = c == std::string::npos ? c : spec.find(':', c + 1);
    if (d == std::string::npos) return -1;
    try {
      HANDLE h = reinterpret_cast<HANDLE>(uintptr_t(std::stoull(spec.substr(7, a - 7))));
      std::string rw = spec.substr(a + 1, b - a - 1);
      int32_t flags = std::stoi(spec.substr(b + 1, c - b - 1));
      int64_t pos = std::stoll(spec.substr(c + 1, d - c - 1));
      vfs::Vfs& v = libcore_vfs();
      int32_t fd = v.install(vfs::wrap_host_handle(h, rw.size() > 0 && rw[0] == 'r', rw.size() > 1 && rw[1] == 'w'),
                             flags & ~(vfs::kO_CREAT | vfs::kO_EXCL | vfs::kO_TRUNC), spec.substr(d + 1));
      if ((flags & vfs::kO_APPEND) == 0) v.lseek(fd, pos, 0 /* SEEK_SET */);
      return fd;
    } catch (const vfs::VfsError&) {
      return -1;
    } catch (const std::exception&) {
      return -1;
    }
  }
  if (spec.rfind("file:", 0) != 0) return -1;
  size_t a = spec.find(':', 5), b = a == std::string::npos ? a : spec.find(':', a + 1);
  if (b == std::string::npos) return -1;
  try {
    int32_t flags = std::stoi(spec.substr(5, a - 5));
    int64_t pos = std::stoll(spec.substr(a + 1, b - a - 1));
    vfs::Vfs& v = libcore_vfs();
    int32_t fd = v.open(spec.substr(b + 1), flags, 0);
    if ((flags & vfs::kO_APPEND) == 0) v.lseek(fd, pos, 0 /* SEEK_SET */);
    return fd;
  } catch (const vfs::VfsError&) {
    return -1;
  } catch (const std::exception&) {  // std::stoi, std::stoll
    return -1;
  }
}

Handle proxy_for(Runtime& rt, uint32_t owner, uint32_t id) {
  State& s = state();
  int64_t nd;
  {
    std::lock_guard<std::mutex> guard(s.lock);
    nd = s.next_proxy++;
    s.proxies[nd] = ProxyData{owner, id, nullptr, {}};
  }
  uint64_t key = (uint64_t(owner) << 32) | id;
  Handle p = Handle(rt.call_static("Landroid/os/BinderProxy;", "getInstance", "(JJ)Landroid/os/BinderProxy;",
                                   {uint32_t(uint64_t(nd)), uint32_t(uint64_t(nd) >> 32), uint32_t(key), uint32_t(key >> 32)}));
  if (p != kNull && long_field(rt, p, "mNativeData") != nd) {  // that binder already had its proxy
    std::lock_guard<std::mutex> guard(s.lock);
    s.proxies.erase(nd);
  }
  return p;
}

// The Parcel `ptr` as a message's data and objects.
void put_parcel(Runtime& rt, int64_t ptr, Message& m, uint32_t target) {
  std::vector<std::pair<uint32_t, Handle>> binders;
  std::vector<std::pair<uint32_t, int32_t>> fds;
  m.data = parcel_wire_data(rt, ptr, binders, fds);
  for (const auto& [off, h] : binders) m.objects.push_back(wire_object(rt, off, h));
  for (const auto& [off, fd] : fds) m.objects.push_back(wire_fd(rt, off, fd, target));
}

// A message's data and objects into the Parcel `ptr`.
void take_parcel(Runtime& rt, int64_t ptr, const Message& m) {
  std::vector<std::unique_ptr<rt::GlobalRef>> keep;  // what proxy_for allocates must survive
  std::vector<std::pair<uint32_t, Handle>> binders;
  std::vector<std::pair<uint32_t, int32_t>> fds;
  for (const WireObject& o : m.objects) {
    if (o.kind == 1) {
      int32_t fd = open_wire_fd(rt, o.fd);
      if (fd < 0) log::warn("process", "descripteur reçu non ouvert : " + o.fd);
      else fds.emplace_back(o.offset, fd);
      continue;
    }
    Handle h = o.owner == self_pid() ? node(rt, o.id) : proxy_for(rt, o.owner, o.id);
    if (h == kNull) continue;
    keep.push_back(std::make_unique<rt::GlobalRef>(rt, h));
    binders.emplace_back(o.offset, h);
  }
  parcel_wire_load(rt, ptr, m.data, binders, fds);
}

// --- Executing a transaction --------------------------------------------------------------------

void execute(Runtime& rt, const Message& t) {
  bool oneway = t.flags & kFlagOneway;
  if (t.code == kPingTransaction) {
    reply_status(t, kOk);
    return;
  }
  Handle target = node(rt, t.target_id);
  if (target == kNull) {
    reply_status(t, kDeadObject);
    return;
  }
  rt::GlobalRef keep_target(rt, target);
  int64_t data = parcel_native_create();
  int64_t reply = oneway ? 0 : parcel_native_create();
  int32_t saved_uid = t_remote_uid, saved_pid = t_remote_pid;
  uint64_t saved_chain = t_chain;
  t_remote_uid = t.sender_uid;
  // 0 in a oneway call, as with the kernel: nobody waits (AttributionSource relies on it). The host's services, which know some
  // of their callers by their process, still see it.
  t_remote_pid = oneway && is_child() ? 0 : int32_t(t.sender_pid);
  t_chain = t.chain;
  SavedIdentity saved_identity = begin_transaction_identity();
  int32_t status = kOk;
  try {
    take_parcel(rt, data, t);
    bool handled = rt.call_virtual(target, "execTransact", "(IJJI)Z",
                                   {t.code, uint32_t(uint64_t(data)), uint32_t(uint64_t(data) >> 32),
                                    uint32_t(uint64_t(reply)), uint32_t(uint64_t(reply) >> 32), t.flags}) != 0;
    if (!handled) status = kUnknownTransaction;
  } catch (const rt::JavaThrow& e) {
    log::warn("process", "transaction " + std::to_string(t.code) + " : " + rt.describe_throwable(e.exception));
    status = kFailed;
  }
  end_transaction_identity(saved_identity);
  t_remote_uid = saved_uid;
  t_remote_pid = saved_pid;
  t_chain = saved_chain;
  if (!oneway) {
    Message r;
    r.txn = t.txn;
    r.sender_pid = self_pid();
    r.target_pid = t.sender_pid;
    r.status = status;
    if (status == kOk) put_parcel(rt, reply, r, t.sender_pid);
    send(t.sender_pid, kReply, r);
  }
  parcel_native_destroy(data);
  if (reply) parcel_native_destroy(reply);
}

void deliver_death(Runtime& rt, int64_t nd) {
  std::vector<std::unique_ptr<rt::GlobalRef>> recipients;
  std::unique_ptr<rt::GlobalRef> self;
  {
    State& s = state();
    std::lock_guard<std::mutex> guard(s.lock);
    auto it = s.proxies.find(nd);
    if (it == s.proxies.end()) return;
    recipients.swap(it->second.recipients);
    self.swap(it->second.self);
  }
  for (const auto& r : recipients) {
    try {
      rt.call_static("Landroid/os/BinderProxy;", "sendDeathNotice",
                     "(Landroid/os/IBinder$DeathRecipient;Landroid/os/IBinder;)V", {r->get(), self ? self->get() : kNull});
    } catch (const rt::JavaThrow& e) {
      log::warn("process", "binderDied : " + rt.describe_throwable(e.exception));
    }
  }
}

uint64_t outgoing_chain() {
  return t_chain ? t_chain : (uint64_t(self_pid()) << 32) | GetCurrentThreadId();
}

// Sends a transaction and waits for its reply, running meanwhile the transactions of its chain.
Message transact(Runtime& rt, uint32_t owner, uint32_t id, uint32_t code, const Message& body, uint32_t flags) {
  State& s = state();
  Message t = body;
  t.txn = s.next_txn++;
  t.sender_pid = self_pid();
  t.sender_uid = outgoing_uid(rt);
  t.target_pid = owner;
  t.target_id = id;
  t.code = code;
  t.flags = flags;
  t.chain = outgoing_chain();
  Message failed;
  failed.status = kDeadObject;
  if (flags & kFlagOneway) {
    {
      std::lock_guard<std::mutex> guard(s.lock);
      if (s.gone.count(owner)) return failed;
    }
    if (!send(owner, kTransaction, t)) return failed;
    Message ok;
    return ok;
  }
  Waiter w;
  w.txn = t.txn;
  w.owner = owner;
  w.tid = GetCurrentThreadId();
  {
    std::shared_ptr<Link> l = link_to(owner);
    w.peer = l ? l->peer : 0;
    std::lock_guard<std::mutex> guard(s.lock);
    if (s.gone.count(owner)) return failed;
    s.pending[w.txn] = &w;
    s.waiting[w.tid].push_back(&w);
  }
  auto forget = [&] {
    std::lock_guard<std::mutex> guard(s.lock);
    s.pending.erase(w.txn);
    auto& v = s.waiting[w.tid];
    v.pop_back();
    if (v.empty()) s.waiting.erase(w.tid);
  };
  if (!send(owner, kTransaction, t)) {
    forget();
    return failed;
  }
  while (true) {
    Message incoming;
    bool have_incoming = false;
    rt.run_blocking([&] {
      std::unique_lock<std::mutex> lk(s.lock);
      s.cv.wait(lk, [&] { return w.done || !w.inbox.empty(); });
      if (!w.inbox.empty()) {
        incoming = std::move(w.inbox.front());
        w.inbox.pop_front();
        have_incoming = true;
      }
    });
    if (!have_incoming) break;
    try {
      execute(rt, incoming);
    } catch (...) {
      forget();
      throw;
    }
  }
  forget();
  return std::move(w.reply);
}

void throw_dead(Runtime& rt) {
  rt.throw_new("Landroid/os/DeadObjectException;", "[AnyAndroid] le processus du binder est mort");
}

ProxyData proxy_data(Runtime& rt, Handle self) {
  int64_t nd = long_field(rt, self, "mNativeData");
  std::lock_guard<std::mutex> guard(state().lock);
  auto it = state().proxies.find(nd);
  if (it == state().proxies.end()) rt.throw_new("Ljava/lang/IllegalStateException;", "BinderProxy inconnu");
  return ProxyData{it->second.owner, it->second.id, nullptr, {}};
}

// With the state's lock held.
bool process_alive(const State& s, uint32_t pid) {
  if (s.gone.count(pid)) return false;
  auto it = s.links.find(pid);
  if (it == s.links.end() && s.parent != 0) it = s.links.find(s.parent);
  return it != s.links.end() && !it->second->dead;
}

// --- Starting a child ---------------------------------------------------------------------------

// A command-line argument quoted as CommandLineToArgvW reads it.
std::wstring quote(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  size_t backslashes = 0;
  for (wchar_t c : arg) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    if (c == L'"') out.append(backslashes * 2 + 1, L'\\');
    else out.append(backslashes, L'\\');
    backslashes = 0;
    out += c;
  }
  out.append(backslashes * 2, L'\\');
  return out + L"\"";
}

// A process just created, and the pipe it will connect to.
struct Started {
  HANDLE pipe = INVALID_HANDLE_VALUE;
  HANDLE process = nullptr;
  DWORD pid = 0;
};

void discard(const Started& s) {
  TerminateProcess(s.process, 1);
  CloseHandle(s.process);
  CloseHandle(s.pipe);
}

// Starts `executable` exec `options` --binder-pipe <a new pipe> `rest`, at `priority` (a Windows
// priority class).
std::optional<Started> create_process(const std::wstring& executable, const std::vector<std::string>& options,
                                      const std::wstring& rest, DWORD priority, std::string& error) {
  static std::atomic<uint32_t> counter{0};
  std::wstring wpipe = text::to_wide(std::string(kPipePrefix) + std::to_string(self_pid()) + "-" + std::to_string(++counter));
  Started s;
  s.pipe = CreateNamedPipeW(wpipe.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 1 << 16,
                            1 << 16, 0, nullptr);
  if (s.pipe == INVALID_HANDLE_VALUE) {
    error = "CreateNamedPipe : erreur " + std::to_string(GetLastError());
    return std::nullopt;
  }
  std::wstring cmd = quote(executable) + L" exec";
  for (const auto& o : options) cmd += L" " + quote(text::to_wide(o));
  cmd += L" --binder-pipe " + quote(wpipe) + L" " + rest;
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  std::vector<wchar_t> line(cmd.begin(), cmd.end());
  line.push_back(0);
  if (!CreateProcessW(executable.c_str(), line.data(), nullptr, nullptr, FALSE, priority, nullptr, nullptr, &si, &pi)) {
    error = "CreateProcess : erreur " + std::to_string(GetLastError());
    CloseHandle(s.pipe);
    return std::nullopt;
  }
  CloseHandle(pi.hThread);
  s.process = pi.hProcess;
  s.pid = pi.dwProcessId;
  return s;
}

// Waits for the process to connect, which it does once its runtime is up; it may die first.
bool await_connection(const Started& s) {
  OVERLAPPED ov{};
  ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  bool connected = ConnectNamedPipe(s.pipe, &ov) != 0 || GetLastError() == ERROR_PIPE_CONNECTED;
  if (!connected && GetLastError() == ERROR_IO_PENDING) {
    HANDLE waits[2] = {ov.hEvent, s.process};
    DWORD w = WaitForMultipleObjects(2, waits, FALSE, 300000);
    DWORD ignored = 0;
    connected = w == WAIT_OBJECT_0 && GetOverlappedResult(s.pipe, &ov, &ignored, FALSE);
    if (!connected) {
      CancelIo(s.pipe);
      GetOverlappedResult(s.pipe, &ov, &ignored, TRUE);  // `ov` is the system's until then
    }
  }
  CloseHandle(ov.hEvent);
  return connected;
}

std::shared_ptr<Link> await_hello(const Started& s, const std::string& name) {
  uint8_t type = 0;
  std::string hello;
  if (!read_frame(s.pipe, type, hello) || type != kHello) return nullptr;
  auto l = std::make_shared<Link>();
  l->name = name;
  l->peer = s.pid;
  l->pipe = s.pipe;
  l->process = s.process;
  log::info("process", "processus " + name + " démarré (pid " + std::to_string(l->peer) + ") : " + hello);
  return l;
}

// The process started by prepare_process, until one application process takes it.
struct Prepared {
  std::mutex lock;
  std::future<std::optional<Started>> process;
};
Prepared& prepared() {
  static auto* p = new Prepared;  // never destroyed: a future waits for its thread
  return *p;
}

// The process prepared in advance becomes `name`; null if there is none left, or if it failed.
std::shared_ptr<Link> specialize_prepared(const std::string& name, const std::string& apk, int32_t uid) {
  std::future<std::optional<Started>> process;
  {
    std::lock_guard<std::mutex> guard(prepared().lock);
    if (!prepared().process.valid()) return nullptr;
    process = std::move(prepared().process);
  }
  std::optional<Started> s = process.get();
  if (!s) return nullptr;
  std::string identity = name;
  identity += '\0';
  identity += apk;
  identity += '\0';
  identity += std::to_string(uid);
  if (await_connection(*s) && write_frame(s->pipe, kIdentity, identity)) {
    if (std::shared_ptr<Link> l = await_hello(*s, name)) return l;
  }
  DWORD code = 0;
  GetExitCodeProcess(s->process, &code);
  log::warn("process", "le processus préparé n'est pas devenu " + name + " (code " + std::to_string(code) + ") : un autre est démarré");
  discard(*s);
  return nullptr;
}

// `apk` and `uid`: another package's process (ADR-012), its APK ("image:<device path>" for a
// system application) and uid; empty and -1: a process of the application itself.
std::shared_ptr<Link> start_child(const std::string& name, const std::string& entry, const std::string& apk, int32_t uid,
                                  std::string& error) {
  const LibcoreConfig& cfg = libcore_config();
  if (cfg.child_executable.empty() || cfg.child_apk.empty()) {
    error = "ce processus ne sait pas en démarrer d'autres (pas de commande d'enfant)";
    return nullptr;
  }
  const std::string& file = apk.empty() ? cfg.child_apk : apk;
  if (entry.empty()) {
    if (std::shared_ptr<Link> l = specialize_prepared(name, file, uid)) return l;
  }
  std::wstring rest = L"--process " + quote(text::to_wide(name));
  if (uid >= 0) rest += L" --uid " + std::to_wstring(uid);
  rest += L" " + quote(text::to_wide(file)) + L" aa.host.ChildProcess";
  if (!entry.empty()) rest += L" " + quote(text::to_wide(entry));
  // Most often it hosts services, providers and receivers: as ActivityManager puts such a process
  // in the background scheduling group (OomAdjuster: PROCESS_STATE_SERVICE,
  // SCHED_GROUP_BACKGROUND, a smaller CPU share), it runs below system_server's priority and that
  // of the application's main process (prepare_process). Without it, GmsCore's three children
  // booting their runtimes at once slowed the first process past Cronet's 4 s QUIC handshake timeout.
  std::optional<Started> s = create_process(cfg.child_executable, cfg.child_options, rest, BELOW_NORMAL_PRIORITY_CLASS, error);
  if (!s) return nullptr;
  std::shared_ptr<Link> l = await_connection(*s) ? await_hello(*s, name) : nullptr;
  if (!l) {
    DWORD code = 0;
    GetExitCodeProcess(s->process, &code);
    error = "le processus " + name + " ne s'est pas relié (code " + std::to_string(code) + ")";
    discard(*s);
  }
  return l;
}

// The pipe to the parent, opened by await_identity or now.
HANDLE open_parent_pipe() {
  HANDLE& pipe = state().parent_pipe;
  if (pipe == INVALID_HANDLE_VALUE) {
    pipe = CreateFileW(text::to_wide(libcore_config().binder_pipe).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                       OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
  }
  return pipe;
}

}  // namespace

uint32_t device_process_id() {
  // The first process starts all the others (link_to).
  const std::string_view pipe = libcore_config().binder_pipe;
  uint32_t pid = 0;
  if (pipe.starts_with(kPipePrefix)) std::from_chars(pipe.data() + kPipePrefix.size(), pipe.data() + pipe.size(), pid);
  return pid != 0 ? pid : self_pid();
}

void prepare_process() {
  const LibcoreConfig& cfg = libcore_config();
  std::lock_guard<std::mutex> guard(prepared().lock);
  prepared().process = std::async(std::launch::async, [exe = cfg.child_executable, options = cfg.child_options] {
    std::string error;
    // The first process asked for is the application's main one, whose activity is on screen
    // (SCHED_GROUP_TOP_APP).
    auto s = create_process(exe, options, L"--prepared aa.host.ChildProcess", NORMAL_PRIORITY_CLASS, error);
    if (!s) log::warn("process", "pas de processus préparé : " + error);
    return s;
  });
}

bool await_identity(Runtime& rt, ProcessIdentity& identity) {
  std::string payload;
  bool told = false;
  rt.run_blocking([&] {
    uint8_t type = 0;
    HANDLE pipe = open_parent_pipe();
    told = pipe != INVALID_HANDLE_VALUE && read_frame(pipe, type, payload) && type == kIdentity;
  });
  size_t first = payload.find('\0'), last = payload.rfind('\0');
  if (!told || first == std::string::npos || first == last) return false;
  identity.name = payload.substr(0, first);
  identity.apk = payload.substr(first + 1, last - first - 1);
  identity.uid = std::stoi(payload.substr(last + 1));
  return true;
}

int32_t remote_calling_uid() { return t_remote_uid; }
int32_t remote_calling_pid() { return t_remote_pid; }

Handle child_context_object(Runtime& rt) {
  if (!is_child()) return kNull;
  static rt::GlobalRef* sm = nullptr;  // the process's life
  if (!sm) {
    DWORD parent;
    {
      std::lock_guard<std::mutex> guard(state().lock);
      parent = state().parent;
    }
    if (parent == 0) rt.throw_new("Ljava/lang/IllegalStateException;", "processus enfant pas encore relié à son parent");
    sm = new rt::GlobalRef(rt, proxy_for(rt, uint32_t(parent), 0));
  }
  return sm->get();
}

void register_process_natives(rt::NativeRegistry& r) {
  const char* processes = "Laa/host/Processes;";
  r.bind(processes, "nativeStart", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;I)I",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string name = text::utf16_to_utf8(a.str(0));
    std::string entry = a.h(1) == kNull ? std::string() : text::utf16_to_utf8(a.str(1));
    std::string apk = a.h(2) == kNull ? std::string() : text::utf16_to_utf8(a.str(2));
    int32_t uid = a.i32(3);
    std::shared_ptr<Link> l;
    std::string error;
    rt.run_blocking([&] { l = start_child(name, entry, apk, uid, error); });
    if (!l) rt.throw_new("Ljava/lang/IllegalStateException;", error);
    add_link(l);
    return rt::ret_int(int32_t(l->peer));
  });
  r.bind(processes, "nativeEnabled", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_bool(libcore_config().processes);
  });
  r.bind(processes, "nativeSystemServer", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    return rt::ret_bool(libcore_config().processes && libcore_config().system_server);
  });
  r.bind(processes, "nativeNameOf", "(I)Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::string name;
    {
      std::lock_guard<std::mutex> guard(state().lock);
      auto it = state().links.find(DWORD(a.i32(0)));
      if (it == state().links.end() || !it->second->process) return kNull;
      name = it->second->name;
    }
    return rt::ret_obj(rt.new_string_utf8(name));
  });
  // PackageManagerService's install, for a child whose uid the new package has: its data directories, before whatever this
  // process says next to that child. False when it is not a child, or is gone.
  r.bind(processes, "nativeShareData", "(ILjava/lang/String;)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == kNull) rt.throw_npe("packageName");
    const std::string package = rt.string_utf8(a.h(1));
    std::shared_ptr<Link> l;
    {
      std::lock_guard<std::mutex> guard(state().lock);
      auto it = state().links.find(DWORD(a.i32(0)));
      if (it != state().links.end() && it->second->process) l = it->second;
    }
    bool sent = false;
    if (l && !l->dead) {
      rt.run_blocking([&] {
        std::lock_guard<std::mutex> guard(l->write);
        sent = write_frame(l->pipe, kShareData, package);
      });
    }
    return rt::ret_bool(sent);
  });
  r.bind(processes, "nativeStop", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::shared_ptr<Link> l;
    {
      std::lock_guard<std::mutex> guard(state().lock);
      auto it = state().links.find(DWORD(a.i32(0)));
      if (it != state().links.end()) l = it->second;
    }
    if (!l || !l->process) rt.throw_new("Ljava/lang/IllegalArgumentException;", "processus inconnu : " + std::to_string(a.i32(0)));
    DWORD code = 0;
    rt.run_blocking([&] {
      if (!l->dead) {
        std::lock_guard<std::mutex> guard(l->write);
        write_frame(l->pipe, kExit, {});
      }
      if (WaitForSingleObject(l->process, 60000) != WAIT_OBJECT_0) TerminateProcess(l->process, 137);
      GetExitCodeProcess(l->process, &code);
    });
    return rt::ret_int(int32_t(code));
  });

  // ProcessRecord.killLocked (SIGKILL): a child ends at once, whatever it is doing. False when it was none, or already gone.
  r.bind(processes, "nativeKill", "(I)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::shared_ptr<Link> l;
    {
      std::lock_guard<std::mutex> guard(state().lock);
      auto it = state().links.find(DWORD(a.i32(0)));
      if (it != state().links.end()) l = it->second;
    }
    bool killed = false;
    if (l && l->process) {
      rt.run_blocking([&] {
        killed = TerminateProcess(l->process, bionic::kKilledBySignal | 9);
        if (killed) WaitForSingleObject(l->process, 5000);  // its files are closed once it has ended
      });
    }
    return rt::ret_bool(killed);
  });

  // The child's side: link to the parent, then wait until told to end (or the parent dies).
  const char* child = "Laa/host/ChildProcess;";
  // Whether the parent has sent something (the identity, before nativeLink), or is gone.
  r.bind(child, "nativeIdentified", "()Z", [](Runtime&, NativeArgs&) -> uint64_t {
    DWORD available = 0;
    HANDLE pipe = open_parent_pipe();
    return pipe == INVALID_HANDLE_VALUE || !PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) || available > 0;
  });
  r.bind(child, "nativeLink", "()V", [](Runtime& rt, NativeArgs&) -> uint64_t {
    const LibcoreConfig& cfg = libcore_config();
    if (cfg.binder_pipe.empty()) rt.throw_new("Ljava/lang/IllegalStateException;", "pas de canal vers le processus parent");
    std::shared_ptr<Link> l;
    DWORD error = 0;
    rt.run_blocking([&] {
      HANDLE pipe = open_parent_pipe();
      ULONG parent = 0;
      if (pipe == INVALID_HANDLE_VALUE || !GetNamedPipeServerProcessId(pipe, &parent)) {
        error = GetLastError();
        return;
      }
      std::string who = cfg.process_name + " pid " + std::to_string(self_pid()) + " uid " + std::to_string(cfg.uid);
      if (!write_frame(pipe, kHello, who)) {
        error = GetLastError();
        return;
      }
      l = std::make_shared<Link>();
      l->name = "parent";
      l->peer = parent;
      l->pipe = pipe;
    });
    if (!l) rt.throw_new("Ljava/lang/IllegalStateException;", "canal vers le processus parent : erreur " + std::to_string(error));
    {
      std::lock_guard<std::mutex> guard(state().lock);
      state().parent = l->peer;
    }
    add_link(l);
    return 0;
  });
  r.bind(child, "nativeAwaitExit", "()V", [](Runtime& rt, NativeArgs&) -> uint64_t {
    State& s = state();
    rt.run_blocking([&] {
      std::unique_lock<std::mutex> lk(s.lock);
      s.cv.wait(lk, [&] { return s.exit_requested; });
    });
    return 0;
  });

  // The binder pool: each thread runs incoming transactions, one at a time.
  r.bind("Laa/host/BinderPool;", "nativeRunOne", "()V", [](Runtime& rt, NativeArgs&) -> uint64_t {
    State& s = state();
    if (!t_pool_thread) {
      t_pool_thread = true;
      std::lock_guard<std::mutex> guard(s.lock);
      ++s.pool_total;
    }
    Work work;
    bool spawn = false;
    rt.run_blocking([&] {
      std::unique_lock<std::mutex> lk(s.lock);
      ++s.pool_idle;
      auto ready = [&]() -> std::deque<Work>::iterator {
        for (auto it = s.pool.begin(); it != s.pool.end(); ++it) {
          if (it->dead_proxy || it->dead_process || !(it->message.flags & kFlagOneway) ||
              !s.async_busy.count(it->message.target_id)) {
            return it;
          }
        }
        return s.pool.end();
      };
      s.cv.wait(lk, [&] { return ready() != s.pool.end(); });
      auto it = ready();
      work = std::move(*it);
      s.pool.erase(it);
      --s.pool_idle;
      if (!work.dead_proxy && !work.dead_process && (work.message.flags & kFlagOneway)) s.async_busy.insert(work.message.target_id);
      spawn = s.pool_idle == 0 && s.pool_total < kMaxPoolThreads;
    });
    // Another thread before this one may block (a nested call waits for its reply).
    if (spawn) rt.call_static("Laa/host/BinderPool;", "spawn", "()V");
    if (work.dead_process) {
      rt.call_static("Laa/host/Processes;", "died", "(I)V", {work.dead_process});
      return 0;
    }
    try {
      if (work.dead_proxy) {
        deliver_death(rt, work.dead_proxy);
      } else {
        execute(rt, work.message);
      }
    } catch (...) {
      if (!work.dead_proxy && (work.message.flags & kFlagOneway)) {
        std::lock_guard<std::mutex> guard(s.lock);
        s.async_busy.erase(work.message.target_id);
        s.cv.notify_all();
      }
      throw;
    }
    if (!work.dead_proxy && (work.message.flags & kFlagOneway)) {
      std::lock_guard<std::mutex> guard(s.lock);
      s.async_busy.erase(work.message.target_id);
      s.cv.notify_all();
    }
    return 0;
  });

  // android.os.BinderProxy (android_util_Binder.cpp, BpBinder).
  const char* bp = "Landroid/os/BinderProxy;";
  r.bind(bp, "transactNative", "(ILandroid/os/Parcel;Landroid/os/Parcel;I)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    ProxyData p = proxy_data(rt, a.h(0));
    if (a.h(2) == kNull) rt.throw_npe("transact : données null");
    Message body;
    put_parcel(rt, parcel_native_ptr(rt, a.h(2)), body, p.owner);
    Message reply = transact(rt, p.owner, p.id, uint32_t(a.i32(1)), body, uint32_t(a.i32(4)));
    if (reply.status == kDeadObject) throw_dead(rt);
    if (reply.status == kFailed) rt.throw_new("Landroid/os/RemoteException;", "[AnyAndroid] la transaction a échoué dans l'autre processus");
    if (reply.status == kUnknownTransaction) return rt::ret_bool(false);
    if (a.h(3) != kNull && !(a.i32(4) & kFlagOneway)) take_parcel(rt, parcel_native_ptr(rt, a.h(3)), reply);
    return rt::ret_bool(true);
  });
  r.bind(bp, "pingBinder", "()Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    ProxyData p = proxy_data(rt, a.h(0));
    return rt::ret_bool(transact(rt, p.owner, p.id, kPingTransaction, Message{}, 0).status == kOk);
  });
  r.bind(bp, "isBinderAlive", "()Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    ProxyData p = proxy_data(rt, a.h(0));
    std::lock_guard<std::mutex> guard(state().lock);
    return rt::ret_bool(process_alive(state(), p.owner));
  });
  r.bind(bp, "getInterfaceDescriptor", "()Ljava/lang/String;", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    ProxyData p = proxy_data(rt, a.h(0));
    Message reply = transact(rt, p.owner, p.id, kInterfaceTransaction, Message{}, 0);
    if (reply.status == kDeadObject) throw_dead(rt);
    if (reply.status != kOk || reply.data.size() < 4) return kNull;
    int32_t len;
    std::memcpy(&len, reply.data.data(), 4);
    if (len < 0 || 4 + size_t(len) * 2 > reply.data.size()) return kNull;
    std::u16string s(size_t(len), u'\0');
    std::memcpy(s.data(), reply.data.data() + 4, size_t(len) * 2);
    return rt::ret_obj(rt.new_string(s));
  });
  r.bind(bp, "getExtension", "()Landroid/os/IBinder;", [](Runtime&, NativeArgs&) -> uint64_t { return kNull; },
         rt::ApiStatus::kPartial, "extensions de Binder ignorées");
  r.bind(bp, "linkToDeathNative", "(Landroid/os/IBinder$DeathRecipient;I)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.h(1) == kNull) rt.throw_npe("recipient");
    ProxyData p = proxy_data(rt, a.h(0));
    int64_t nd = long_field(rt, a.h(0), "mNativeData");
    auto self = std::make_unique<rt::GlobalRef>(rt, a.h(0));
    auto recipient = std::make_unique<rt::GlobalRef>(rt, a.h(1));
    {
      // One look for both: a process that ends in between would never be told of.
      std::lock_guard<std::mutex> guard(state().lock);
      if (process_alive(state(), p.owner)) {
        ProxyData& d = state().proxies[nd];
        if (!d.self) d.self = std::move(self);
        d.recipients.push_back(std::move(recipient));
        return 0;
      }
    }
    throw_dead(rt);
    return 0;
  });
  r.bind(bp, "unlinkToDeathNative", "(Landroid/os/IBinder$DeathRecipient;I)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    int64_t nd = long_field(rt, a.h(0), "mNativeData");
    std::lock_guard<std::mutex> guard(state().lock);
    auto it = state().proxies.find(nd);
    if (it == state().proxies.end()) return rt::ret_bool(false);
    auto& v = it->second.recipients;
    for (auto rec = v.begin(); rec != v.end(); ++rec) {
      if ((*rec)->get() == a.h(1)) {
        v.erase(rec);
        if (v.empty()) it->second.self.reset();
        return rt::ret_bool(true);
      }
    }
    return rt::ret_bool(false);
  });
  r.bind(bp, "isFrozenStateChangeCallbackSupportedNative", "()Z", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(bp, "addFrozenStateChangeCallbackNative", "(Landroid/os/IBinder$FrozenStateChangeCallback;)V",
         [](Runtime& rt, NativeArgs&) -> uint64_t {
           rt.throw_new("Ljava/lang/UnsupportedOperationException;", "processus jamais gelés");
           return 0;
         });
  r.bind(bp, "removeFrozenStateChangeCallbackNative", "(Landroid/os/IBinder$FrozenStateChangeCallback;)Z",
         [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  static const int64_t finalizer = register_free_function([](int64_t nd) {
    std::lock_guard<std::mutex> guard(state().lock);
    state().proxies.erase(nd);
  });
  r.bind(bp, "getNativeFinalizer", "()J", [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_long(finalizer); });
}

}  // namespace aa::bridge
