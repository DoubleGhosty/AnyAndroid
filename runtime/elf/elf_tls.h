#pragma once

// Thread-local storage of Android x86_64 shared objects on Windows (G4-J8, ADR-009).
//
// bionic's thread pointer is %fs: a library reads its slots at %fs:8*k (tls_defines.h: SELF at
// %fs:0, the stack guard at %fs:0x28, which every function built with -fstack-protector reads
// twice). On Windows x64 the base of %fs is 0 and a program cannot set it, so such a read faults
// at address 8*k. A vectored exception handler decodes the faulting instruction of a loaded
// library, checks that it addresses %fs by an absolute displacement (the form compilers emit for
// slots), and patches it in place, once: the segment prefix 0x64 (%fs) becomes 0x65 (%gs) and the
// displacement that of a slot of the thread's TEB (TlsSlots, gs:0x1480 + 8*index of a TlsAlloc
// index), same length. Each bionic slot has its Windows TLS index, set for each thread that runs
// library code (attach_thread): SELF points to the thread's bionic thread area, whose words are
// the slots' values, the stack guard is the process's random value (bionic copies one value into
// every thread). Other forms (a %fs access through a register, initial- and local-exec TLS at
// negative offsets) are reported and left to fault.
//
// ELF TLS (PT_TLS, the general-dynamic model of shared objects from API 29): each library with a
// TLS segment is a module; __tls_get_addr allocates a thread's block of a module on first use
// from the segment's template (initialized data, then zeros).

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "elf/elf_loader.h"

namespace aa::elf {

// bionic's x86_64 slots (bionic/libc/platform/bionic/tls_defines.h, android-17.0.0_r1).
constexpr int kTlsSlotSelf = 0, kTlsSlotThreadId = 1, kTlsSlotStackGuard = 5, kBionicTlsSlots = 10;

// The calling thread's bionic thread area, set up once per thread (idempotent, cheap), and the stack a library may
// count on from here (commit_stack: an ART thread's, 1 MiB). Called each time a thread enters library code.
void attach_thread();
// Makes `room` bytes of the calling thread's stack below this call usable at once, or all of it. Windows commits a
// stack page by page as its guard page is touched, and its compilers touch every page of a large frame in order; those
// of Linux do not, since the whole stack is there. A frame past the guard page would end the process without a word:
// the exception itself has no stack to be delivered on.
void commit_stack(size_t room);
// The process's stack guard (bionic's __stack_chk_guard, in every thread's slot).
uintptr_t stack_guard();
// Where it is kept, the symbol __stack_chk_guard.
void* stack_guard_variable();
// android_reset_stack_guards: another value, for the calling thread and those to come.
AA_SYSV void reset_stack_guard();
// The calling thread's thread pointer: what %fs:0 reads (its thread area).
uintptr_t thread_pointer();

// The executable ranges of a loaded library, where %fs accesses are patched.
void register_code(uintptr_t begin, uintptr_t end, const std::string& library);
void unregister_code(uintptr_t begin, uintptr_t end);
// Whether `address` is in the executable code of a loaded x86_64 library (bionic's fault signals).
bool is_library_code(uintptr_t address);

// A %fs access by absolute address, as decoded from the bytes at an instruction.
struct FsAccess {
  size_t prefix = 0;         // offset of the 0x64 prefix
  size_t displacement = 0;   // offset of the address field
  size_t width = 4;          // its size: 4 (ModRM with SIB 0x25) or 8 (moffs of A0-A3)
  uint64_t address = 0;      // the address it reads or writes (the base of %fs being 0)
  size_t length = 0;         // bytes decoded up to the end of the address field
};
// Decodes the instruction at `code` (up to `size` bytes): its %fs access by absolute address, or
// nullopt for any other instruction (no %fs prefix, register-relative addressing...).
std::optional<FsAccess> decode_fs_access(const uint8_t* code, size_t size);
// Sites patched so far in the process.
size_t patched_fs_sites();

// ELF TLS modules: registered by Library::load for a PT_TLS segment (its template in the
// library's mapping), id > 0.
size_t register_tls_module(const void* image, size_t file_size, size_t mem_size, size_t align);
void unregister_tls_module(size_t id);
// __tls_get_addr(tls_index*): the address of `offset` in the calling thread's block of `module`.
struct TlsIndex {
  uint64_t module, offset;
};
AA_SYSV void* tls_get_addr(const TlsIndex* index);
// The calling thread's block of `module`, or nullptr while it has none.
void* tls_block(size_t module);
// The calling thread's blocks (begin, end, module), and their end (pthread_exit).
void for_each_tls_block(const std::function<void(void*, void*, size_t)>& f);
void free_tls_blocks();
// Called with each block's begin and end when it is made and before it is freed (nullptr: nobody).
using TlsListener = void(AA_SYSV*)(void* begin, void* end);
void set_tls_listeners(TlsListener created, TlsListener destroyed);

}  // namespace aa::elf
