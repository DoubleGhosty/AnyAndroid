#pragma once

#include <cstdint>
#include <string>
#include <string_view>

// The name of a thread as Linux keeps it (task_struct::comm): at most 15 bytes of any value, held in the
// description of the Windows thread, one UTF-16 unit for each byte. What pthread_setname_np, prctl(PR_SET_NAME),
// Thread.setName and Process.setArgV0 give, and what /proc/<pid>/task/<tid>/comm shows.
namespace aa {

// Names the thread `tid` (0: the calling one); false when there is no such thread.
bool set_thread_name(uint32_t tid, std::string_view name);
// Its name, "" without one. A character that is no byte (a name Windows or a driver gave) is '?'.
std::string thread_name(uint32_t tid);
// What ART and zygote keep of a longer name (SetThreadName, art/libartbase/base/utils.cc): its last 15 bytes when
// it has a '.' and no '@' (the end of a class or package name), else the first ones.
std::string short_thread_name(std::string_view name);

}  // namespace aa
