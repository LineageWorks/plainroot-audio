#include "pipewire_runtime.hpp"

#include <pipewire/pipewire.h>

#include <cstddef>
#include <mutex>

namespace plainroot::audio::internal {
namespace {

std::mutex runtime_mutex;
std::size_t runtime_users = 0;

}  // namespace

void acquire_pipewire_runtime() noexcept {
  std::lock_guard lock(runtime_mutex);
  if (runtime_users == 0) pw_init(nullptr, nullptr);
  ++runtime_users;
}

void release_pipewire_runtime() noexcept {
  std::lock_guard lock(runtime_mutex);
  if (runtime_users == 0) return;
  if (--runtime_users == 0) pw_deinit();
}

}  // namespace plainroot::audio::internal
