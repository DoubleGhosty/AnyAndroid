#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "dex-engine/code.h"
#include "dex-engine/dex_file.h"
#include "dex-engine/native_registry.h"

// Object model, class linker, threads and invocation for the AnyAndroid DEX
// runtime.
//
// References are 32-bit handles (8-bit generation + 24-bit slot index, 0 is
// null), which keeps Dalvik's 32-bit register model intact and lets the
// collector detect stale references. Memory is reclaimed by a mark-sweep
// collector (see gc.cpp) whose roots are precise for heap objects and
// conservative for native stacks.
//
// Threads: Java threads are Windows threads. A global interpreter lock (the
// "GIL", see ADR-003) serialises execution of Java code; it is released at
// blocking points (sleep, wait, join, contended monitors) and periodically at
// safepoints. Every call into the runtime must happen inside a Runtime::Scope.
namespace aa::rt {

using Handle = uint32_t;
constexpr Handle kNull = 0;
// sun.misc.Unsafe offset of an instance field: an opaque cookie,
// kFieldOffsetBase + 4 * slot (also java.lang.reflect.Field.offset).
constexpr int64_t kFieldOffsetBase = 8;

struct Class;
struct Method;
struct VmThread;
class Runtime;

// Native state attached to an object by framework classes (e.g. the window
// node behind a TextView). Peers are only accessed through checked casts.
struct NativePeer {
  virtual ~NativePeer() = default;
  // Reports the Java objects this peer keeps alive (GC strong references).
  virtual void trace(std::vector<Handle>& out) const {}
  // Clears references to objects that did not survive (weak references).
  virtual void sweep_weak(const std::function<bool(Handle)>& is_live) {}
  // Called on objects about to be freed, before any of them is destroyed.
  virtual void on_collect(const std::function<bool(Handle)>& is_live) {}
};

struct Monitor;

struct Object {
  Class* klass = nullptr;
  std::vector<uint32_t> fields;
  std::unique_ptr<NativePeer> peer;
  std::unique_ptr<Monitor> monitor;  // inflated on first use
  virtual ~Object();
};

struct StringObject final : Object {
  std::u16string value;
};

struct ArrayObject final : Object {
  uint32_t length = 0;
  uint8_t width = 4;  // bytes per element
  std::vector<uint8_t> data;
};

struct ClassPeer final : NativePeer {
  Class* cls = nullptr;
};

struct VmThread;

// java.lang.Thread state.
// The native side of a java.lang.Thread; the rest of its state (name,
// priority, daemon, target, handler...) is in libcore's fields of the object.
struct ThreadPeer final : NativePeer {
  VmThread* vm = nullptr;  // set once started (or for attached threads)
  bool started = false;
  bool pending_interrupt = false;  // without libcore: interrupt() before start()
};

struct Method;
struct Field;

// java.lang.reflect.Method/Constructor and Field state.
struct MethodPeer final : NativePeer {
  Method* method = nullptr;
};
struct FieldPeer final : NativePeer {
  Field* field = nullptr;
};

struct AnnotationPeer final : NativePeer {
  Class* anno_class = nullptr;
  const dex::DexFile* dex = nullptr;
  std::unordered_map<std::string, dex::EncodedValue> elements;
  std::vector<Handle> allocated;
  void trace(std::vector<Handle>& out) const override {
    out.insert(out.end(), allocated.begin(), allocated.end());
  }
};

// java.lang.ref.Reference state. Soft references are kept strong.
struct ReferencePeer final : NativePeer {
  Handle referent = kNull;
  bool weak = true;
  void trace(std::vector<Handle>& out) const override {
    if (!weak) out.push_back(referent);
  }
  void sweep_weak(const std::function<bool(Handle)>& is_live) override {
    if (weak && referent && !is_live(referent)) referent = kNull;
  }
};

// The state of a Throwable is in libcore's fields (detailMessage, cause,
// stackTrace, suppressedExceptions, backtrace). Without libcore only, the
// suppressed exceptions (libcore's List) stay here.
struct ThrowablePeer final : NativePeer {
  std::vector<Handle> suppressed;  // addSuppressed
  bool suppression_enabled = true;  // Throwable(String, Throwable, false, boolean)
  void trace(std::vector<Handle>& out) const override { out.insert(out.end(), suppressed.begin(), suppressed.end()); }
};

// A frame of an internal stack trace (ART's methods-and-PCs array): the dex
// pc of the frame's current instruction, or kNativePc (dex::kDexNoIndex) for
// a method run natively (declared native, implemented by the bridge, or a
// proxy method).
struct TraceFrame {
  Method* method = nullptr;
  uint32_t dex_pc = 0;
};

// An internal stack trace (Thread::CreateInternalStackTrace): the native peer
// of a Throwable's backtrace object, which Throwable.nativeGetStackTrace turns
// into StackTraceElements, and of StackStreamFactory's stack anchor.
struct BacktracePeer final : NativePeer {
  std::vector<TraceFrame> frames;
};

// An annotation_item read from a DEX file: visibility (0 build, 1 runtime,
// 2 system), type, and its elements in the file's order (sorted by name).
struct EncodedAnnotation {
  uint8_t visibility = 0;
  std::string type_descriptor;
  std::vector<std::pair<std::string, dex::EncodedValue>> elements;
  const dex::DexFile* dex = nullptr;
  const dex::EncodedValue* element(std::string_view name) const;
};

// An annotation_set_item, in the file's order (sorted by type index).
struct AnnotationSet {
  std::vector<EncodedAnnotation> items;
  // The annotation of this type and visibility, or nullptr.
  const EncodedAnnotation* find(std::string_view descriptor, uint8_t visibility) const;
};

struct FieldAnnotations {
  std::vector<std::string> signature;  // dalvik.annotation.Signature
  AnnotationSet annotations;
};

struct MethodAnnotations {
  std::vector<std::string> signature;       // dalvik.annotation.Signature
  std::vector<std::string> throws_classes;  // dalvik.annotation.Throws (class descriptors)
  AnnotationSet annotations;
  // The parameter annotations item, absent (empty) when the method has none.
  std::vector<AnnotationSet> parameter_annotations;
};

struct ClassAnnotations {
  bool inner = false;      // InnerClass: a member, local or anonymous class
  bool anonymous = false;  // InnerClass with a null name
  std::string inner_name;  // simple name of a member or local class
  int32_t inner_flags = 0;
  std::string enclosing_class;               // EnclosingClass (descriptor), or empty
  std::optional<uint32_t> enclosing_method;  // EnclosingMethod: method index in the class's DEX
  std::vector<std::string> member_classes;   // MemberClasses (descriptors)
  std::vector<std::string> signature;        // dalvik.annotation.Signature
  AnnotationSet annotations;
};

struct Field {
  Class* owner = nullptr;
  std::string name;
  std::string type;
  uint32_t access = 0;
  uint32_t slot = 0;
  uint32_t field_idx = dex::kNoIndex;
  std::function<uint64_t(Runtime&)> native_init;
  std::unique_ptr<FieldAnnotations> annotations_;
  bool is_static() const { return access & dex::kAccStatic; }
  bool wide() const { return type.size() == 1 && (type[0] == 'J' || type[0] == 'D'); }
  bool is_reference() const { return !type.empty() && (type[0] == 'L' || type[0] == '['); }
  const FieldAnnotations& annotations();
};

struct Method {
  Class* owner = nullptr;
  std::string name;
  std::string signature;
  uint32_t access = 0;
  uint32_t arg_words = 0;  // including the receiver
  // Bytecode implementation.
  const dex::DexFile* dex = nullptr;
  uint32_t method_idx = 0;
  uint32_t code_off = 0;
  std::unique_ptr<PreparedCode> code;
  bool code_failed = false;
  // Native implementation (framework).
  NativeFn native;
  ApiStatus status = ApiStatus::kSupported;
  std::string note;
  bool reported = false;  // stub/partial usage already logged
  // Profile (`exec --profile`, RuntimeOptions::profile): calls and
  // instructions executed in this method's own frames (callees excluded).
  uint64_t profile_calls = 0;
  uint64_t profile_instructions = 0;
  // JNI implementation registered with RegisterNatives (System V ABI).
  void* jni_fn = nullptr;
  // @CriticalNative, once known (-1 before its first call): its function takes neither the JNIEnv nor the class.
  int8_t critical_native = -1;
  // Method of a proxy class: the interface method it implements
  // (ArtMethod::GetInterfaceMethodIfProxy).
  Method* interface_method = nullptr;
  std::unique_ptr<MethodAnnotations> annotations_;

  bool is_static() const { return access & dex::kAccStatic; }
  bool is_abstract() const { return !native && !jni_fn && code_off == 0; }
  char return_type() const { return signature.empty() ? 'V' : signature[signature.find(')') + 1]; }
  std::string pretty() const;
  const MethodAnnotations& annotations();
};

struct DexCache {
  const dex::DexFile* dex = nullptr;
  bool boot = false;  // boot class path (libcore, framework)
  bool host = false;  // AnyAndroid's host code (ADR-006), after the boot class path
  // Class loader that registered this application DEX file (DexFile natives,
  // ADR-006 J2): the defining loader of its classes. kNull until one does.
  Handle loader = kNull;
  std::vector<Class*> types;
  std::vector<Field*> fields;
  std::vector<Method*> methods;  // static/direct resolution
  std::vector<Handle> strings;
  // java.lang.invoke constants: resolved MethodType objects (by prototype) and
  // the CallSite of each call site, bound once by its bootstrap method.
  std::vector<Handle> method_types;
  std::vector<Handle> call_sites;
};

struct Class {
  enum class State { kLinked, kInitializing, kInitialized, kFailed };

  std::string descriptor;
  Class* super = nullptr;
  std::vector<Class*> interfaces;
  uint32_t access = 0;
  bool framework = false;  // provided by the native registry
  bool boot = false;       // defined by the boot class path (libcore mode)
  bool host = false;       // defined by the host DEX, or derived from such a class (ADR-006)
  bool phantom = false;    // unknown interface replaced by an empty one
  int8_t finalizable = -1; // ART's kAccClassIsFinalizable, computed on first allocation (-1: not yet)
  char primitive = 0;      // 'I', 'Z', ... for primitive classes
  Class* component = nullptr;
  DexCache* dex_cache = nullptr;
  uint32_t class_def_idx = 0;
  std::vector<std::unique_ptr<Field>> fields;
  std::vector<std::unique_ptr<Method>> methods;
  uint32_t instance_slots = 0;
  std::vector<uint32_t> ref_slots;  // instance slots holding references (incl. superclasses)
  std::vector<uint32_t> statics;
  State state = State::kLinked;
  VmThread* init_thread = nullptr;  // thread running <clinit>
  Handle mirror = kNull;
  std::unordered_map<std::string, Method*> vcache;
  // The receiver class's override of a resolved method (select_virtual), by resolved method.
  std::unordered_map<const Method*, Method*> overrides;
  ApiStatus status = ApiStatus::kSupported;

  bool is_interface() const { return access & dex::kAccInterface; }
  bool is_abstract() const { return access & dex::kAccAbstract; }
  bool is_array() const { return component != nullptr; }
  Method* declared_method(std::string_view name, std::string_view sig) const;
  Field* declared_field(std::string_view name, std::string_view type) const;
  std::string java_name() const;
  // System and runtime annotations.
  const ClassAnnotations& annotations();
  ClassAnnotations& mutable_annotations();
  // Class.getSimpleName(): "" for an anonymous class, the InnerClass name for
  // a member or local class, "T[]" for arrays.
  std::string simple_name();

 private:
  void load_annotations();
  std::unique_ptr<ClassAnnotations> annotations_;
};

// A Java exception in flight, propagated with C++ exceptions.
struct JavaThrow {
  Handle exception;
};

// System.exit(): unwinds to the host.
struct ExitRequest {
  int code;
};

// Unwinds a Java thread when the runtime shuts down. Never caught by Java code.
struct ThreadKill {};

struct Frame {
  Method* method;
  uint32_t pc;                    // kNativePc for native frames
  const uint32_t* regs = nullptr;  // register file or native arguments (GC roots)
  uint32_t nregs = 0;
};
constexpr uint32_t kNativePc = 0xFFFFFFFF;

struct Monitor {
  struct Waiter {
    bool notified = false;
  };
  VmThread* owner = nullptr;
  uint32_t count = 0;
  std::condition_variable_any entry;    // threads waiting to acquire
  std::condition_variable_any waitset;  // threads in Object.wait()
  std::vector<Waiter*> waiters;
};

// The register files of a thread's interpreted frames, taken and given back in stack order
// (Runtime::execute) instead of one heap allocation per call. Chunks never move while frames
// point into them (Frame::regs, the collector's roots); a chunk too small for a frame is
// replaced only when no frame uses it.
class RegisterStack {
 public:
  struct Mark {
    size_t chunk, top;
  };
  // n zeroed registers; `mark` receives what release() needs to give them back.
  uint32_t* take(size_t n, Mark& mark) {
    mark = {chunk_, top_};
    if (chunks_.empty() || top_ + n > sizes_[chunk_]) {
      size_t next = chunks_.empty() ? 0 : chunk_ + 1;
      if (next == chunks_.size()) {
        sizes_.resize(next + 1, 0);  // first: a failure then leaves chunks_ as it was
        chunks_.emplace_back();
      }
      if (sizes_[next] < n) {
        // The size only once the memory is there: a failed allocation must not leave a chunk
        // that claims registers it does not have.
        const size_t size = std::max<size_t>(kChunkWords, n);
        chunks_[next] = std::make_unique<uint32_t[]>(size);
        sizes_[next] = size;
      }
      chunk_ = next;
      top_ = 0;
    }
    uint32_t* r = chunks_[chunk_].get() + top_;
    top_ += n;
    std::memset(r, 0, n * sizeof(uint32_t));
    return r;
  }
  void release(const Mark& mark) {
    chunk_ = mark.chunk;
    top_ = mark.top;
  }

 private:
  static constexpr size_t kChunkWords = size_t(1) << 15;
  std::vector<std::unique_ptr<uint32_t[]>> chunks_;
  std::vector<size_t> sizes_;
  size_t chunk_ = 0, top_ = 0;
};

// A Java thread: either a Windows thread started by Thread.start(), or an
// existing thread attached to the runtime (main, UI).
struct VmThread {
  Runtime* rt = nullptr;
  uint32_t id = 0;
  uint32_t os_tid = 0;  // the host thread's id (what gettid() reports in it)
  std::string name;
  Handle peer = kNull;  // java.lang.Thread (created lazily for attached threads)
  // Thread.setCurrentThreadNative (ART's SetCurrentPeer, VirtualThread.mount): what
  // Thread.currentThread() returns instead of `peer`, the carrier; kNull: the carrier.
  Handle current_peer = kNull;
  bool daemon = false;
  bool attached = false;
  std::vector<Frame> frames;
  RegisterStack registers;  // the register files of the interpreted frames
  uint64_t budget_used = 0;
  uint32_t poll_count = 0;
  // GIL state.
  std::unique_lock<std::mutex> gil;
  int scope_depth = 0;
  bool in_vm = false;          // inside a Scope (running or parked)
  char* parked_sp = nullptr;   // stack position while parked (conservative scan)
  const char* stack_high = nullptr;
  std::jmp_buf parked_regs;    // callee-saved registers spilled while parked
  // Blocking state.
  bool interrupted = false;
  bool park_permit = false;  // LockSupport.unpark() permit
  // java.lang.Thread.State ordinal (RUNNABLE 1, BLOCKED 2, WAITING 3,
  // TIMED_WAITING 4), set by the owner around its blocking waits.
  int32_t java_state = 1;
  // Runtime::make_throwable running an exception's constructor: an exception
  // thrown meanwhile has its fields set directly.
  int32_t constructing_exception = 0;
  bool alive = true;
  std::condition_variable_any sleep_cv;
  Monitor* waiting_on = nullptr;
  std::thread os;
  // JNI local references of the native frames of this thread.
  std::vector<Handle> jni_locals;
  void* jni_env = nullptr;
};

// Strong reference held by native code outside the Java heap (tasks, host
// state). Copyable; the object stays alive while one copy exists.
class GlobalRef {
 public:
  GlobalRef() = default;
  GlobalRef(Runtime& rt, Handle h);
  GlobalRef(const GlobalRef& other);
  GlobalRef& operator=(const GlobalRef& other);
  ~GlobalRef();
  Handle get() const { return h_; }

 private:
  Runtime* rt_ = nullptr;
  Handle h_ = kNull;
};

struct RuntimeOptions {
  bool trace = false;
  // Per-method counters (Method::profile_*, `exec --profile`). Off, they are
  // not touched: the interpreter tests a flag hoisted out of its loop.
  bool profile = false;
  uint32_t max_depth = 1000;
  size_t max_objects = 4'000'000;
  uint32_t max_array_length = 64u << 20;
  // Instruction budget per top-level call (0 = unlimited). Protects the UI
  // thread against runaway loops in tests and scripted runs.
  uint64_t max_instructions = 0;
  // Collection is triggered when the live heap doubles, but never below these.
  size_t gc_min_objects = 200'000;
  size_t gc_min_bytes = 32u << 20;
  // While a process starts, the first collection waits for more than that (Heap::PostForkChildAction,
  // android-17.0.0_r1: the heap may grow to its limit for 2 s, then to a quarter of it, 64 MB on
  // most devices, for 8 more, "to avoid GC during app launch"). One bound here, about that quarter
  // in objects: ours take more memory than ART's. 0 ms: as at any other time.
  uint32_t gc_startup_ms = 0;
  size_t gc_startup_objects = 1'000'000;
  size_t gc_startup_bytes = 64u << 20;
  bool verbose_gc = false;
  // ADR-006: when set, each call from the framework into an object of the
  // host DEX (a local system service) is written here, one line per call
  // ("service : PackageService.getApplicationInfo"), for reference traces.
  std::FILE* service_trace = nullptr;
};

// Arguments of a native method, as raw 32-bit registers.
class NativeArgs {
 public:
  NativeArgs(Runtime& rt, const uint32_t* regs, uint32_t count) : rt_(rt), regs_(regs), count_(count) {}

  uint32_t count() const { return count_; }
  uint32_t raw(uint32_t i) const;
  int32_t i32(uint32_t i) const { return int32_t(raw(i)); }
  bool z(uint32_t i) const { return raw(i) != 0; }
  float f32(uint32_t i) const;
  int64_t i64(uint32_t i) const;
  double f64(uint32_t i) const;
  Handle h(uint32_t i) const { return raw(i); }
  Object* obj(uint32_t i) const;      // may be null
  Object& self() const;               // argument 0, null-checked
  std::u16string str(uint32_t i) const;  // NullPointerException if null
  std::u16string str_or(uint32_t i, std::u16string_view fallback) const;

 private:
  Runtime& rt_;
  const uint32_t* regs_;
  uint32_t count_;
};

inline uint64_t ret_int(int32_t v) { return uint32_t(v); }
inline uint64_t ret_bool(bool v) { return v ? 1 : 0; }
inline uint64_t ret_obj(Handle h) { return h; }
inline uint64_t ret_long(int64_t v) { return uint64_t(v); }
inline uint64_t ret_float(float v) {
  uint32_t b;
  std::memcpy(&b, &v, 4);
  return b;
}
inline uint64_t ret_double(double v) {
  uint64_t b;
  std::memcpy(&b, &v, 8);
  return b;
}

struct GcStats {
  uint64_t collections = 0;
  uint64_t freed = 0;
  uint64_t last_live = 0;
  double last_ms = 0;
  double total_ms = 0;            // every collection
  uint64_t bytes_allocated = 0;   // since start (VMDebug's art.gc.bytes-allocated)
  uint64_t bytes_freed = 0;       // by the collections
};

class Runtime {
 public:
  explicit Runtime(RuntimeOptions options = {});
  ~Runtime();
  Runtime(const Runtime&) = delete;
  Runtime& operator=(const Runtime&) = delete;

  // Holds the GIL for the calling OS thread, attaching it as a Java thread
  // on first use. Scopes nest; only the outermost one acquires/releases.
  class Scope {
   public:
    explicit Scope(Runtime& rt, const char* thread_name = "main");
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

   private:
    Runtime& rt_;
    VmThread* thread_;
  };

  NativeRegistry& registry() { return registry_; }
  // The JNI implementation of an application's native method that RegisterNatives did not bind:
  // a symbol of the loaded .so files (ART's FindNativeMethod: Java_ short name, then long name),
  // or nullptr with `detail` holding the UnsatisfiedLinkError message. Set by the bridge (G4).
  using NativeMethodResolver = std::function<void*(Runtime& rt, Method* m, std::string& detail)>;
  void set_native_method_resolver(NativeMethodResolver resolver) { native_resolver_ = std::move(resolver); }
  // Called on the calling thread before each native method of a loaded library runs (the ELF
  // layer's thread area: %fs slots, G4-J8).
  void set_native_thread_hook(void (*hook)()) { native_thread_hook_ = hook; }
  // Native methods in translated code (the arm64 libraries, ADR-013): whether `fn` is such code, and its call with
  // AAPCS64's registers (X0-X7, D0-D7) and stack words. The result is D0's bits when `fp`, X0 otherwise.
  struct TranslatedCalls {
    bool (*is_code)(const void* fn) = nullptr;
    uint64_t (*call)(const void* fn, const uint64_t* x, const uint64_t* d, const uint64_t* stack, size_t words, bool fp) = nullptr;
  };
  void set_translated_calls(const TranslatedCalls& calls) { translated_calls_ = calls; }
  const RuntimeOptions& options() const { return options_; }
  RuntimeOptions& mutable_options() { return options_; }
  // Makes the classes of a DEX file loadable. The file must outlive the runtime.
  void add_dex(const dex::DexFile* dex);
  // Adds a DEX file of the boot class path (AOSP libcore and framework, G2).
  // Its classes take precedence over the bridge and over application code,
  // except the VM core classes (is_vm_core_class), which stay native.
  void add_boot_dex(const dex::DexFile* dex);
  // Adds AnyAndroid's host DEX (system services, ADR-006) after the boot class
  // path: its classes cannot be replaced by the application's. An abstract
  // method a host class leaves unimplemented answers a neutral value (null, 0,
  // false) and is logged once, instead of AbstractMethodError.
  void add_host_dex(const dex::DexFile* dex);
  bool libcore_mode() const { return boot_mode_; }

  // --- Classes -------------------------------------------------------------
  Class* find_class(std::string_view descriptor);    // NoClassDefFoundError if absent
  Class* lookup_class(std::string_view descriptor);  // nullptr if absent
  // Class already defined, without loading it.
  Class* loaded_class(std::string_view descriptor) const;
  // Class of the boot space (VM core, boot class path, host DEX, bridge),
  // loaded if needed; nullptr when only application DEX files define it.
  Class* lookup_boot_class(std::string_view descriptor);
  // Defines (without initialising) a class from an application DEX file, as
  // DexFile.defineClassNative does. There is one class namespace (ADR-006 J2):
  // the boot space wins and a class already defined is returned as is.
  Class* define_synthetic_class(std::string descriptor, Class* super, std::vector<Class*> interfaces,
                                uint32_t access = dex::kAccPublic | dex::kAccFinal);
  Class* define_class(const dex::DexFile* dex, std::string_view descriptor);

  // Class namespaces per class loader (ART's ClassLinker): an application class is identified
  // by its descriptor and its defining loader (that of its DexCache), so two loaders may each
  // define a class of the same name (two copies of a library, as the application and a system
  // package of the process both ship). From a loader: the boot space first (parent-first),
  // then the classes it defined, the DEX files it registered, its parent loaders
  // (loader_parent), and last the DEX files no loader has claimed (the runtime's own main DEX).
  // nullptr when none defines it.
  Class* lookup_for_loader(Handle loader, std::string_view descriptor);
  // A type named in code of `context` (its DexCache's loader; the boot space for boot classes
  // and without context). NoClassDefFoundError if absent, as find_class.
  Class* find_class_from(const Class* context, std::string_view descriptor);
  // The parent of a class loader (ClassLoader.parent), supplied by the bridge; kNull for the
  // boot class loader. Unset: no delegation between application loaders.
  std::function<Handle(Handle)> loader_parent;
  // The class defined by `loader` under that name, without loading it.
  Class* loaded_class_in(Handle loader, std::string_view descriptor) const;
  // Classes defined by the boot space rather than by application DEX files
  // (arrays: by their element type).
  static bool in_boot_space(const Class* cls);
  // Application DEX files (add_dex), in order, and their caches.
  std::vector<const dex::DexFile*> app_dex_files() const;
  DexCache* find_dex_cache(const dex::DexFile* dex);
  void ensure_initialized(Class* cls);
  bool is_assignable(const Class* from, const Class* to) const;
  bool instance_of(Handle h, const Class* to);
  Class* class_of(Handle h);
  std::vector<Class*> loaded_classes() const;

  // --- Objects -------------------------------------------------------------
  // nullptr for null; VerifyError for an invalid or stale handle. Inline: every field and
  // array access and every invoke-virtual goes through it.
  Object* object(Handle h) {
    if (h == kNull) return nullptr;
    const uint32_t idx = h & 0xFFFFFF;
    if (idx != 0 && idx < slots_.size()) {
      const Slot& s = slots_[idx];
      if (s.obj && s.gen == (h >> 24)) return s.obj.get();
    }
    invalid_handle(h);
  }
  Object& nonnull(Handle h, std::string_view what) {  // NullPointerException
    Object* o = object(h);
    if (!o) throw_npe(what);
    return *o;
  }
  bool is_valid_handle(Handle h) const;
  template <typename P>
  P* peer(Handle h) {
    Object* o = object(h);
    return o ? dynamic_cast<P*>(o->peer.get()) : nullptr;
  }
  Handle alloc(Class* cls);
  // ART's IsFinalizable: the class or a superclass declares finalize()V, except Object and
  // Enum of the boot class path.
  bool is_finalizable(Class* cls);
  Handle new_string(std::u16string value);
  // Replaces the characters of a string and keeps ART's `count` field
  // ((length << 1) | uncompressed flag), read directly by libcore, in sync.
  void set_string_value(StringObject& s, std::u16string value);
  Handle new_string_utf8(std::string_view utf8);
  Handle intern(const std::u16string& value);
  Handle new_array(Class* array_class, int32_t length);
  Handle new_array(std::string_view descriptor, int32_t length);
  // Only new_array creates objects of an array class, always ArrayObjects (alloc refuses array
  // classes): the class says what the object is, without a dynamic_cast.
  ArrayObject& array(Handle h, std::string_view what) {
    Object& o = nonnull(h, what);
    if (!o.klass->is_array()) not_an_array(o);
    return static_cast<ArrayObject&>(o);
  }
  // A String object is a StringObject (alloc and new_string); other classes are checked.
  StringObject* as_string(Handle h) {
    Object* o = object(h);
    if (o && string_class_ && o->klass == string_class_) return static_cast<StringObject*>(o);
    return dynamic_cast<StringObject*>(o);
  }
  std::u16string string_value(Handle h);  // toString() for non-strings, NPE for null
  std::string string_utf8(Handle h);
  Handle class_mirror(Class* cls);
  Class* mirror_class(Handle h);
  size_t object_count() const { return live_objects_; }
  // Live objects of `cls`, or of any class assignable to it (VMDebug.countInstancesOfClass).
  uint64_t count_instances(const Class* cls, bool assignable) const;

  // --- Invocation ----------------------------------------------------------
  uint64_t invoke(Method* method, const uint32_t* args, uint32_t nargs);
  // Runs the method's own bytecode even when an intrinsic replaces it: the intrinsic's way to
  // keep the original behaviour in the cases it does not change.
  uint64_t invoke_bytecode(Method* method, const uint32_t* args, uint32_t nargs);
  Method* resolve_virtual(Class* cls, std::string_view name, std::string_view sig);
  // invoke-virtual's selection (JVMS 5.4.6, ART's FindVirtualMethod then the vtable): the
  // method resolved in the referenced class, then the receiver's override of it, the first
  // class up from the receiver's that declares one able to override it: neither static nor
  // private, and in the same runtime package (descriptor package and loader) when the resolved
  // method is package-private. A private resolved method is invoked as is.
  Method* select_virtual(Class* receiver, Class* referenced, std::string_view name, std::string_view sig);
  // The same from the method resolved in the referenced class (nullptr: inherited from an
  // interface, resolve_virtual), cached by resolved method.
  Method* select_override(Class* receiver, Method* resolved, std::string_view name, std::string_view sig);
  // The method a call site names, resolved in its referenced class (nullptr if not declared there
  // or in its superclasses).
  static Method* resolve_in_class(Class* referenced, std::string_view name, std::string_view sig);
  Method* find_static(Class* cls, std::string_view name, std::string_view sig);
  uint64_t call_virtual(Handle receiver, std::string_view name, std::string_view sig,
                        std::vector<uint32_t> extra_args = {});
  uint64_t call_static(std::string_view cls, std::string_view name, std::string_view sig,
                       std::vector<uint32_t> args = {});
  // Resets the instruction budget of the current thread (new top-level event).
  void reset_budget();
  // invoke-polymorphic (VarHandle, MethodHandle): handled by the registry's
  // polymorphic handler, typed by the call-site prototype.
  uint64_t invoke_polymorphic(Class* declared, const std::string& name, const std::string& callsite,
                              const uint32_t* args, uint32_t count);
  // const-method-type, const-method-handle and invoke-custom: handled by the
  // registry's invoke-dynamic handlers for the referrer `m`.
  Handle resolve_method_type(Method* m, uint32_t proto_idx);
  Handle resolve_method_handle(Method* m, uint32_t method_handle_idx);
  uint64_t invoke_custom(Method* m, uint32_t call_site_idx, const uint32_t* args, uint32_t count);
  // Resolution from bytecode (also for the DEX constants of java.lang.invoke).
  Class* resolve_type(DexCache& cache, uint32_t type_idx);
  Handle resolve_string(DexCache& cache, uint32_t string_idx);
  Field* resolve_field(DexCache& cache, uint32_t field_idx, bool is_static);
  [[noreturn]] void missing_method(Class* referenced, std::string_view name, std::string_view sig, bool is_static);
  // Opaque, bounds-checked identifiers of fields for code that stores them in
  // Java objects (ART's Field.getArtField(), VarHandle): never raw pointers.
  uint64_t field_cookie(Field* f);
  Field* field_from_cookie(uint64_t cookie);
  uint64_t method_cookie(Method* m);
  Method* method_from_cookie(uint64_t cookie);
  // java.lang.reflect objects of a member, as ART's
  // Executable::InitializeFromArtMethod and Field::CreateFromArtField make
  // them: the member as a peer and, for libcore's classes, the fields their
  // Java code reads (declaringClass, artMethod, accessFlags, dexMethodIndex;
  // type, artFieldIndex, offset).
  Handle reflect_method(Method* m);
  Handle reflect_field(Field* f);
  // The member of such an object; nullptr for any other object.
  Method* reflected_method(Handle h);
  Field* reflected_field(Handle h);

  // --- Threads and monitors ---------------------------------------------------
  VmThread* current_thread() const { return running_; }
  // Thread.currentThread(): the current peer set by setCurrentThreadNative, else the
  // carrier's (carrier_thread_peer, Thread.currentCarrierThread()).
  Handle current_thread_peer();
  Handle carrier_thread_peer();
  void set_current_thread_peer(Handle thread);
  // Thread.start(): creates a Windows thread that runs `peer.run()`.
  VmThread* start_thread(Handle peer, const std::string& name, bool daemon);
  void monitor_enter(Handle h);
  void monitor_exit(Handle h);
  bool holds_lock(Handle h);
  // Object.wait(millis): 0 = forever. Throws InterruptedException.
  void monitor_wait(Handle h, int64_t millis);
  void monitor_notify(Handle h, bool all);
  void sleep(int64_t millis);  // Thread.sleep, interruptible
  // LockSupport.park/unpark (Unsafe.park): one permit per thread. `time` is
  // relative nanoseconds (0 = no timeout) or, when absolute, epoch milliseconds.
  void park_current(bool absolute, int64_t time);
  void unpark(Handle thread_peer);
  // Thread.getState()'s ordinal for a java.lang.Thread (nativeGetStatus):
  // NEW or TERMINATED without a live thread, depending on `started`.
  int32_t thread_state(Handle thread_peer, bool started);
  void yield_thread();
  // Runs fn() with the GIL released, for a blocking system call (sockets):
  // other Java threads run meanwhile. fn must not touch Java objects, nor the
  // runtime; the caller's stack stays visible to the collector, as in park().
  // A waiting fn returns soon once shutting_down() (the runtime joins every
  // thread); run_blocking then ends the thread.
  void run_blocking(const std::function<void()>& fn);
  bool shutting_down() const { return shutting_down_; }
  void interrupt(VmThread* t);
  bool join(VmThread* t, int64_t millis);  // false on timeout
  VmThread* thread_of_peer(Handle peer);
  // The threads alive now (started or attached), in their creation order.
  std::vector<VmThread*> live_threads() const;
  // Waits until every non-daemon thread started by Thread.start() has ended.
  void wait_for_non_daemon_threads();
  // Stops every started thread (ThreadKill) and joins them. Called by ~Runtime.
  void shutdown_threads();
  // Called by the interpreter: GC, GIL hand-off and shutdown checks.
  void safepoint();
  // What ART does with the exception that ends a thread (Thread::HandleUncaughtExceptions):
  // libcore's Thread.dispatchUncaughtException, which calls the pre-handler, then the thread's
  // handler, its group's or the default one. Without libcore, the core's handlers, then the hook
  // below. False when nothing took the exception (the main thread, without libcore).
  bool dispatch_uncaught_exception(VmThread* t, Handle exception);
  std::function<void(VmThread*, Handle)> on_uncaught_exception;
  // A handler of an uncaught exception is running: if the process ends now, that is why.
  bool died_of_exception() const { return died_of_exception_; }
  // System.exit() called from a started thread.
  std::function<void(int)> on_exit_request;

  // --- Garbage collection -----------------------------------------------------
  void collect_garbage();
  void request_gc() { gc_requested_ = true; }
  const GcStats& gc_stats() const { return gc_stats_; }
  // Extra roots supplied by the host (activities, pending intents...).
  size_t add_root_provider(std::function<void(std::vector<Handle>&)> provider);
  void remove_root_provider(size_t id);
  void add_global(Handle h);
  void remove_global(Handle h);

  // --- Exceptions ----------------------------------------------------------
  [[noreturn]] void throw_new(std::string_view descriptor, std::u16string_view message);
  [[noreturn]] void throw_new(std::string_view descriptor, std::string_view utf8_message = {});
  [[noreturn]] void throw_npe(std::string_view what);
  [[noreturn]] void invalid_handle(Handle h);
  [[noreturn]] void not_an_array(const Object& o);
  // An Android/Java API the prototype does not implement was called. Logs it,
  // records it and raises java.lang.NoSuchMethodError with an explicit message.
  [[noreturn]] void throw_unsupported(std::string_view api, std::string_view reason = {});
  // A new exception of class `cls`, with this message (if has_message) and
  // cause (if any): its own constructor runs, as in ART's
  // ThrowNewWrappedException, or its fields are set directly.
  Handle make_throwable(Class* cls, std::u16string_view message, bool has_message, Handle cause = kNull);
  std::string describe_throwable(Handle h);  // "java.lang.X: message\n  at ..."
  // Thread::CreateInternalStackTrace: the frames of `t` (the current thread
  // when null), innermost first, without the leading frames of Throwable's
  // own methods (constructors, fillInStackTrace).
  std::vector<TraceFrame> internal_stack_trace(const VmThread* t = nullptr) const;
  // ArtMethod::GetLineNumFromDexPC for a method that is not a proxy one: -2
  // for a frame run natively or a method without code, the line of the dex pc
  // (DexFile::line_for_pc), -1 without debug information.
  static int32_t line_number(const Method* m, uint32_t dex_pc);
  // Class::GetSourceFile: nullptr for a class without one (generated
  // classes, no source_file_idx).
  static const std::string* source_file(const Class* c);
  // CreateStackTraceElement (thread.cc): the StackTraceElement of a frame.
  Handle stack_trace_element(const TraceFrame& f);
  // StackTraceElement.toString() of that element: "pkg.C.m(C.java:12)".
  std::string describe_frame(const TraceFrame& f) const;

  // --- Diagnostics ---------------------------------------------------------
  struct Stats {
    uint64_t instructions = 0;
    uint64_t invocations = 0;
    uint64_t native_calls = 0;
    uint64_t threads_started = 0;
  };
  const Stats& stats() const { return stats_; }
  const std::set<std::string>& unsupported_apis() const { return unsupported_; }
  const std::set<std::string>& stub_apis() const { return stubs_used_; }
  const std::vector<std::string>& phantom_classes() const { return phantoms_; }

  // Disassembly of a method's prepared code, for debugging.
  std::string disassemble(Method* method);

  // Canonical objects owned by native code (boxed-value cache, singletons).
  std::unordered_map<std::string, Handle>& object_cache() { return object_cache_; }

 private:
  friend class Scope;
  friend class NativeArgs;
  friend struct JniBridge;

  struct Slot {
    std::unique_ptr<Object> obj;
    uint32_t bytes = 0;
    uint8_t gen = 1;
  };

  Class* load_class(std::string_view descriptor);
  bool defined_in_boot_space(std::string_view descriptor) const;
  Class* define_from_registry(const NativeClassSpec& spec);
  void merge_boot_bytecode(Class* cls);
  Class* define_from_dex(DexCache& cache, uint32_t class_def_idx);
  Class* define_array(std::string_view descriptor, Class* component = nullptr);
  Class* missing_class(std::string_view descriptor);  // throws NoClassDefFoundError
  Class* define_primitive(char c);
  Class* define_phantom_interface(std::string_view descriptor);
  void compute_ref_slots(Class* cls);
  void initialize_statics(Class* cls);
  void note_native_call(Method& m);
  void trace_service_call(VmThread* t, Method* m, Handle self, bool implemented);
  Handle store(std::unique_ptr<Object> obj, size_t bytes);
  void heap_limit_reached();

  uint64_t execute(Method* method, const uint32_t* args, uint32_t nargs);
  uint64_t invoke_jni(Method* method, const uint32_t* args, uint32_t nargs);
  PreparedCode& prepared(Method* m);

  Class* first_framework_ancestor(Class* cls);

  // Threads (threads.cpp).
  VmThread* attach_current_thread(const std::string& name);
  void acquire_gil(VmThread* t);
  void release_gil(VmThread* t);
  // Blocks on `cv` with the GIL released until pred() is true or the timeout
  // (ms, 0 = none) expires; returns pred(). Throws ThreadKill on shutdown.
  // The GIL is taken back as acquire_gil does, counted among its waiters.
  bool park(VmThread* t, std::condition_variable_any& cv, const std::function<bool()>& pred, int64_t timeout_ms);
  // Takes the GIL for t, counted in gil_waiters_ so that the running thread
  // hands it off at its next safepoints.
  void lock_gil_counted(VmThread* t);
  void thread_main(VmThread* t);
  VmThread* attached_thread();  // VmThread of the calling OS thread, if attached
  void detach_current_thread();
  Monitor& monitor_of(Object& o);
  void check_interrupted(VmThread* t);


  RuntimeOptions options_;
  NativeRegistry registry_;
  std::unordered_map<std::string, std::unique_ptr<Class>> classes_;
  std::unordered_set<std::string> loading_;
  std::vector<std::unique_ptr<DexCache>> dex_caches_;
  std::vector<Slot> slots_;
  std::vector<uint32_t> free_slots_;
  size_t live_objects_ = 0;
  size_t heap_bytes_ = 0;
  size_t gc_object_threshold_ = 0;
  size_t gc_byte_threshold_ = 0;
  const std::chrono::steady_clock::time_point created_ = std::chrono::steady_clock::now();
  std::atomic<bool> gc_requested_{false};
  bool in_gc_ = false;
  GcStats gc_stats_;
  // References cleared by a collection that have a queue, waiting for the next
  // safepoint to be handed to libcore (deliver_cleared_references, gc.cpp).
  std::vector<Handle> cleared_references_;
  bool delivering_references_ = false;
  bool daemons_started_ = false;
  void deliver_cleared_references();
  void start_daemons();
  std::unordered_map<Handle, uint32_t> globals_;
  std::map<size_t, std::function<void(std::vector<Handle>&)>> root_providers_;
  size_t next_root_provider_ = 1;
  std::unordered_map<std::u16string, Handle> interned_;
  std::unordered_map<std::string, Handle> object_cache_;

  // Threads.
  std::mutex gil_;
  std::condition_variable_any gil_handoff_;
  std::atomic<int> gil_waiters_{0};
  uint64_t gil_generation_ = 0;
  VmThread* running_ = nullptr;
  std::vector<std::unique_ptr<VmThread>> threads_;
  std::condition_variable_any threads_cv_;  // a started thread ended
  uint32_t next_thread_id_ = 1;
  std::atomic<bool> shutting_down_{false};
  uint64_t instance_id_ = 0;
  std::atomic<bool> died_of_exception_{false};
  // Native-side state owned by the runtime (JNI environments, JavaVM).
  std::vector<std::shared_ptr<void>> native_state_;
  void* java_vm_ = nullptr;
  NativeMethodResolver native_resolver_;
  void (*native_thread_hook_)() = nullptr;
  TranslatedCalls translated_calls_;

  Stats stats_;
  bool boot_mode_ = false;
  std::vector<Field*> field_cookies_;
  std::unordered_map<Field*, uint64_t> field_cookie_of_;
  std::vector<Method*> method_cookies_;
  std::unordered_map<Method*, uint64_t> method_cookie_of_;
  std::set<std::string> unsupported_;
  std::set<std::string> stubs_used_;
  std::vector<std::string> phantoms_;
  Class* string_class_ = nullptr;
  int64_t string_count_slot_ = -2;  // -2: not looked up yet, -1: no such field
};

// Registers java.lang.Object, String, Class, Thread, the Throwable hierarchy,
// java.lang.ref and the few interfaces the runtime itself depends on.
void register_core_classes(NativeRegistry& registry);
// What libcore's Thread constructors set up besides the native peer (field
// initializers such as blockerLock), for every Thread object, including those
// the runtime creates for threads started outside Java.
void init_thread_object(Runtime& rt, Handle thread);
// thread.group.<name>(sig) when libcore's ThreadGroup has that method: its
// bookkeeping of the threads it enumerates (addUnstarted, add,
// threadStartFailed, threadTerminated). False without a group or method.
bool call_thread_group(Runtime& rt, Handle thread, std::string_view name, std::string_view sig);
// libcore's fields of a Throwable (Android 17): detailMessage, cause (the
// throwable itself while not initialized), stackTrace, suppressedExceptions,
// backtrace. Null when `throwable` has no such field.
uint32_t* throwable_field(Runtime& rt, Handle throwable, std::string_view name, std::string_view type);
// What Throwable(String, Throwable) leaves in those fields, without running
// it: the message (if any), the cause (the throwable itself when null), and
// a backtrace of the current stack.
void init_throwable_fields(Runtime& rt, Handle throwable, const std::u16string_view* message, Handle cause);
// Thread::Destroy, as a thread ends: nativePeer cleared (Thread.alive()
// false), then the waiters on Thread.lock (libcore's join) notified.
void thread_destroyed(Runtime& rt, Handle thread);

}  // namespace aa::rt
