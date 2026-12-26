#pragma once

// The users and groups of Android (users.cpp): bionic's own database, which the libcore's
// Os.getpwnam and the NIO file attributes read too.

#include <cstdint>
#include <optional>
#include <string>

namespace aa::bionic {

struct User {
  std::string name, dir, shell;
  uint32_t uid = 0;  // and its group
};
std::optional<User> user_by_id(uint32_t uid);
std::optional<User> user_by_name(const std::string& name);
std::optional<std::string> group_name(uint32_t gid);
std::optional<uint32_t> group_id(const std::string& name);

}  // namespace aa::bionic
