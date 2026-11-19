#pragma once

namespace plainroot::audio::internal {

void acquire_pipewire_runtime() noexcept;
void release_pipewire_runtime() noexcept;

}  // namespace plainroot::audio::internal
