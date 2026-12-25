// Stop-the-world mark-sweep collector.
//
// Runs on the thread that holds the GIL, so every other Java thread is parked
// (or outside the VM). Roots:
//  - precise: class mirrors and reference-typed statics, resolved strings,
//    interned strings, native caches, global references, host root providers,
//    thread objects, JNI local references, cleared references waiting to be
//    handed to libcore;
//  - conservative: interpreter register files and native frame arguments
//    (any 32-bit value that is a live handle), and the native stacks of the
//    threads inside the VM (32-bit handles and 64-bit Object pointers).
// Heap objects are traced precisely (reference fields, reference arrays,
// NativePeer::trace). Objects never move, so conservative roots are safe:
// they can only retain garbage, never free a live object.

#include <algorithm>
#include <chrono>
#include <cstring>

#include "common/log.h"
#include "dex-engine/runtime.h"

namespace aa::rt {

void Runtime::collect_garbage() {
  if (in_gc_ || !running_) return;
  in_gc_ = true;
  gc_requested_ = false;
  auto start = std::chrono::steady_clock::now();

  std::vector<uint8_t> marks(slots_.size(), 0);
  std::vector<uint32_t> work;
  auto mark = [&](Handle h) {
    if (!is_valid_handle(h)) return;
    uint32_t idx = h & 0xFFFFFF;
    if (!marks[idx]) {
      marks[idx] = 1;
      work.push_back(idx);
    }
  };

  // The words of the native stacks that may be Object pointers. The objects are looked up among
  // them afterwards (mark_pointed_to), and not they among the objects: they are far fewer.
  std::vector<uintptr_t> words;
  auto scan_range = [&](const char* lo, const char* hi) {
    if (!lo || !hi || hi <= lo) return;
    const char* p = reinterpret_cast<const char*>((reinterpret_cast<uintptr_t>(lo) + 3) & ~uintptr_t(3));
    for (; p + 4 <= hi; p += 4) {
      uint32_t v;
      std::memcpy(&v, p, 4);
      mark(v);
      if ((reinterpret_cast<uintptr_t>(p) & 7) == 0 && p + 8 <= hi) {
        uintptr_t word;
        std::memcpy(&word, p, 8);
        if (word > 0xFFFF && word % alignof(Object) == 0) words.push_back(word);
      }
    }
  };

  // --- Roots ---------------------------------------------------------------------
  for (const auto& [name, cls] : classes_) {
    mark(cls->mirror);
    for (const auto& f : cls->fields) {
      if (f->is_static() && f->is_reference() && f->slot < cls->statics.size()) mark(cls->statics[f->slot]);
    }
  }
  for (const auto& cache : dex_caches_) {
    mark(cache->loader);
    for (Handle h : cache->strings) mark(h);
    for (Handle h : cache->method_types) mark(h);
    for (Handle h : cache->call_sites) mark(h);
  }
  for (const auto& [s, h] : interned_) mark(h);
  for (const auto& [k, h] : object_cache_) mark(h);
  for (const auto& [h, n] : globals_) mark(h);
  for (Handle h : cleared_references_) mark(h);
  std::vector<Handle> extra;
  for (const auto& [id, provider] : root_providers_) provider(extra);
  for (Handle h : extra) mark(h);

  std::jmp_buf here;
  setjmp(here);
  volatile char marker = 0;
  for (const auto& t : threads_) {
    mark(t->peer);
    mark(t->current_peer);
    for (Handle h : t->jni_locals) mark(h);
    for (const Frame& f : t->frames) {
      for (uint32_t i = 0; i < f.nregs; ++i) mark(f.regs[i]);
    }
    if (!t->in_vm) continue;
    if (t.get() == running_) {
      scan_range(reinterpret_cast<const char*>(&here), reinterpret_cast<const char*>(&here) + sizeof here);
      scan_range(const_cast<const char*>(&marker), t->stack_high);
    } else if (t->parked_sp) {
      scan_range(reinterpret_cast<const char*>(&t->parked_regs),
                 reinterpret_cast<const char*>(&t->parked_regs) + sizeof t->parked_regs);
      scan_range(t->parked_sp, t->stack_high);
    }
  }

  auto mark_pointed_to = [&] {
    std::sort(words.begin(), words.end());
    words.erase(std::unique(words.begin(), words.end()), words.end());
    if (words.empty()) return;
    // One bit per hash of a word: nearly every object is ruled out without a search.
    constexpr size_t kBits = size_t(1) << 18;
    std::vector<uint64_t> maybe(kBits / 64, 0);
    auto bit = [](uintptr_t w) { return size_t((uint64_t(w) >> 3) * 0x9E3779B97F4A7C15ull >> 46); };
    for (uintptr_t w : words) maybe[bit(w) / 64] |= uint64_t(1) << (bit(w) % 64);
    for (uint32_t i = 1; i < slots_.size(); ++i) {
      const uintptr_t at = reinterpret_cast<uintptr_t>(slots_[i].obj.get());
      if (at == 0 || marks[i] || !(maybe[bit(at) / 64] >> (bit(at) % 64) & 1)) continue;
      if (std::binary_search(words.begin(), words.end(), at)) {
        marks[i] = 1;
        work.push_back(i);
      }
    }
  };
  mark_pointed_to();

  // --- Mark ------------------------------------------------------------------------
  std::vector<Handle> traced;
  auto drain = [&] {
    while (!work.empty()) {
      uint32_t idx = work.back();
      work.pop_back();
      Object* o = slots_[idx].obj.get();
      if (o->klass) {
        for (uint32_t s : o->klass->ref_slots) {
          if (s < o->fields.size()) mark(o->fields[s]);
        }
        if (auto* a = dynamic_cast<ArrayObject*>(o); a && a->klass->component && !a->klass->component->primitive) {
          for (uint32_t i = 0; i < a->length; ++i) {
            Handle h;
            std::memcpy(&h, &a->data[size_t(i) * 4], 4);
            mark(h);
          }
        }
      }
      if (o->peer) {
        traced.clear();
        o->peer->trace(traced);
        for (Handle h : traced) mark(h);
      }
    }
  };
  drain();

  // --- Weak references, then sweep ----------------------------------------------------
  // As ART's ReferenceProcessor: a weak (or phantom) reference whose referent
  // is no longer strongly reachable is cleared, and when it has a queue and is
  // not enqueued yet (queueNext null, Reference.isEnqueuable), it waits in
  // cleared_references_ for deliver_cleared_references(). No Java code runs
  // here: the collection may have started inside an allocation.
  auto is_live = [&](Handle h) { return is_valid_handle(h) && marks[h & 0xFFFFFF] != 0; };
  std::vector<uint32_t> dying;
  const Class* ref_cls = loaded_class("Ljava/lang/ref/Reference;");
  const Field* queue_f = ref_cls ? ref_cls->declared_field("queue", "Ljava/lang/ref/ReferenceQueue;") : nullptr;
  const Field* queue_next_f = ref_cls ? ref_cls->declared_field("queueNext", "Ljava/lang/ref/Reference;") : nullptr;
  auto clear_and_queue = [&](uint32_t i, Object* o, ReferencePeer* ref) {
    ref->referent = kNull;
    if (queue_f && queue_next_f && queue_f->slot < o->fields.size() && queue_next_f->slot < o->fields.size() &&
        o->fields[queue_f->slot] != kNull && o->fields[queue_next_f->slot] == kNull) {
      cleared_references_.push_back(Handle(i | (uint32_t(slots_[i].gen) << 24)));
    }
  };
  // Finalizers, in ReferenceProcessor::ProcessReferences's order: the soft and weak references
  // whose referent is unmarked are cleared first; then every FinalizerReference (linked from
  // FinalizerReference.head, so marked) whose referent is unmarked keeps it, and all it
  // reaches, alive for the FinalizerDaemon (EnqueueFinalizerReferences): the referent moves to
  // the zombie field (what FinalizerReference.get returns) and the reference is queued on
  // FinalizerReference.queue. Phantom references and system weaks are processed afterwards,
  // against the marks the finalizable objects added.
  const Class* finalizer_cls = loaded_class("Ljava/lang/ref/FinalizerReference;");
  const Field* zombie_f = finalizer_cls ? finalizer_cls->declared_field("zombie", "Ljava/lang/Object;") : nullptr;
  if (zombie_f) {
    const Class* phantom_cls = loaded_class("Ljava/lang/ref/PhantomReference;");
    std::vector<uint32_t> finalizable;
    for (uint32_t i = 1; i < slots_.size(); ++i) {
      if (!slots_[i].obj || !marks[i]) continue;
      Object* o = slots_[i].obj.get();
      auto* ref = o->peer ? dynamic_cast<ReferencePeer*>(o->peer.get()) : nullptr;
      if (!ref || !ref->weak || ref->referent == kNull || is_live(ref->referent)) continue;
      if (o->klass == finalizer_cls) {
        finalizable.push_back(i);
      } else if (!phantom_cls || !is_assignable(o->klass, phantom_cls)) {
        clear_and_queue(i, o, ref);
      }
    }
    for (uint32_t i : finalizable) mark(static_cast<ReferencePeer*>(slots_[i].obj->peer.get())->referent);
    drain();
    for (uint32_t i : finalizable) {
      Object* o = slots_[i].obj.get();
      auto* ref = static_cast<ReferencePeer*>(o->peer.get());
      if (zombie_f->slot < o->fields.size()) o->fields[zombie_f->slot] = ref->referent;
      clear_and_queue(i, o, ref);
    }
  }
  for (uint32_t i = 1; i < slots_.size(); ++i) {
    if (!slots_[i].obj) continue;
    if (!marks[i]) {
      dying.push_back(i);
      continue;
    }
    Object* o = slots_[i].obj.get();
    if (!o->peer) continue;
    auto* ref = dynamic_cast<ReferencePeer*>(o->peer.get());
    if (!ref) {
      o->peer->sweep_weak(is_live);
      continue;
    }
    if (!ref->weak || ref->referent == kNull || is_live(ref->referent)) continue;
    clear_and_queue(i, o, ref);
  }
  for (uint32_t i : dying) {
    if (slots_[i].obj->peer) slots_[i].obj->peer->on_collect(is_live);
  }
  for (uint32_t i : dying) {
    Slot& s = slots_[i];
    heap_bytes_ -= std::min<size_t>(heap_bytes_, s.bytes);
    gc_stats_.bytes_freed += s.bytes;
    s.obj.reset();
    s.bytes = 0;
    s.gen = uint8_t(s.gen + 1);
    if (s.gen == 0) s.gen = 1;
    free_slots_.push_back(i);
  }
  live_objects_ -= dying.size();
  gc_object_threshold_ = std::max(options_.gc_min_objects, live_objects_ * 2);
  gc_byte_threshold_ = std::max(options_.gc_min_bytes, heap_bytes_ * 2);

  double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  gc_stats_.collections++;
  gc_stats_.freed += dying.size();
  gc_stats_.last_live = live_objects_;
  gc_stats_.last_ms = ms;
  gc_stats_.total_ms += ms;
  if (options_.verbose_gc || log::enabled(log::Level::Debug)) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "collecte #%llu : %zu objets libérés, %zu vivants, %.1f Mio, %.2f ms",
                  static_cast<unsigned long long>(gc_stats_.collections), dying.size(), live_objects_,
                  double(heap_bytes_) / (1 << 20), ms);
    log::write(options_.verbose_gc ? log::Level::Info : log::Level::Debug, "gc", buf);
  }
  in_gc_ = false;
}

// Hands the references the collector cleared to libcore, like ART's
// ReferenceProcessor::ClearedReferenceTask: linked into a circular list
// through pendingNext and passed to ReferenceQueue.add, whose
// ReferenceQueueDaemon enqueues them and runs the sun.misc.Cleaner thunks on
// its own thread (ReferenceQueue.enqueuePending). Called at a safepoint, with
// the GIL, never inside the collection. Without libcore (no
// ReferenceQueue.add), references are never enqueued.
void Runtime::deliver_cleared_references() {
  if (delivering_references_ || cleared_references_.empty()) return;
  const Class* queue_cls = loaded_class("Ljava/lang/ref/ReferenceQueue;");
  const Class* ref_cls = loaded_class("Ljava/lang/ref/Reference;");
  const Field* pending_f = ref_cls ? ref_cls->declared_field("pendingNext", "Ljava/lang/ref/Reference;") : nullptr;
  if (!queue_cls || !pending_f || !queue_cls->declared_method("add", "(Ljava/lang/ref/Reference;)V")) {
    cleared_references_.clear();
    return;
  }
  delivering_references_ = true;
  struct Done {
    bool& flag;
    ~Done() { flag = false; }
  } done{delivering_references_};
  try {
    start_daemons();  // may allocate and collect: the references are still roots
    std::vector<Handle> list;
    list.swap(cleared_references_);
    for (size_t i = 0; i < list.size(); ++i) {
      nonnull(list[i], "référence").fields.at(pending_f->slot) = list[(i + 1) % list.size()];
    }
    call_static("Ljava/lang/ref/ReferenceQueue;", "add", "(Ljava/lang/ref/Reference;)V", {list.front()});
  } catch (const JavaThrow& t) {
    log::warn("gc", "références non remises à la libcore : " + describe_throwable(t.exception));
  }
}

// ART starts all of libcore's daemons with Daemons.start() when the runtime
// starts. AnyAndroid starts the ReferenceQueueDaemon and the FinalizerDaemon
// on the first delivery (nothing reaches their queues before): not the
// FinalizerWatchdogDaemon, whose 10 s limit an interpreter can exceed, nor
// the heap tasks (HeapTaskDaemon). Daemons.start() creates zygoteStartLatch,
// counted down by each thread, before starting them.
void Runtime::start_daemons() {
  if (daemons_started_) return;
  daemons_started_ = true;
  Class* daemons = lookup_class("Ljava/lang/Daemons;");
  Class* latch_cls = lookup_class("Ljava/util/concurrent/CountDownLatch;");
  const Field* start_latch_f =
      daemons ? daemons->declared_field("zygoteStartLatch", "Ljava/util/concurrent/CountDownLatch;") : nullptr;
  if (!latch_cls || !start_latch_f) return;
  std::vector<Handle> instances;
  for (std::string name : {"ReferenceQueueDaemon", "FinalizerDaemon"}) {
    std::string descriptor = "Ljava/lang/Daemons$" + name + ";";
    Class* cls = lookup_class(descriptor);
    const Field* instance_f = cls ? cls->declared_field("INSTANCE", descriptor) : nullptr;
    if (!instance_f) return;
    ensure_initialized(cls);
    instances.push_back(cls->statics.at(instance_f->slot));
  }
  ensure_initialized(daemons);
  GlobalRef latch(*this, alloc(latch_cls));
  call_virtual(latch.get(), "<init>", "(I)V", {uint32_t(instances.size())});
  daemons->statics.at(start_latch_f->slot) = latch.get();
  for (Handle daemon : instances) call_virtual(daemon, "start", "()V");
}

uint64_t Runtime::count_instances(const Class* cls, bool assignable) const {
  uint64_t count = 0;
  for (const Slot& s : slots_) {
    if (!s.obj) continue;
    const Class* k = s.obj->klass;
    if (k == cls || (assignable && is_assignable(k, cls))) ++count;
  }
  return count;
}

}  // namespace aa::rt
