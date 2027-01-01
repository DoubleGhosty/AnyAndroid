#pragma once

#include <cstdint>
#include <vector>

// The threads of this process as /proc shows them: by the numbers gettid() and Process.myTid() give, which are
// Windows' own.
namespace aa::vfs {

// The live ones, ascending.
std::vector<uint32_t> thread_ids();
bool is_own_thread(uint32_t tid);
// The thread Linux calls the group's leader, the application's main one: the first that named the process
// (set_process_name), until then the oldest.
uint32_t leader_thread();
void set_leader_thread(uint32_t tid);  // the first call counts

}  // namespace aa::vfs
