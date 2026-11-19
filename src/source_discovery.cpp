#include <plainroot/audio/audio.h>
#include "pipewire_runtime.hpp"

#include <pipewire/context.h>
#include <pipewire/core.h>
#include <pipewire/keys.h>
#include <pipewire/pipewire.h>
#include <pipewire/proxy.h>
#include <pipewire/thread-loop.h>
#include <spa/utils/dict.h>
#include <spa/utils/hook.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace {

struct SourceEntry {
  uint32_t global_id = 0;
  plainroot_audio_source_kind kind = PLAINROOT_AUDIO_SOURCE_INPUT_NODE;
  std::string node_name;
  std::string display_name;
};

void set_error(char* destination, uint32_t capacity,
               const char* message) noexcept {
  if (destination != nullptr && capacity > 0)
    std::snprintf(destination, capacity, "%s", message);
}

class PipeWireSourceDiscovery final {
 public:
  explicit PipeWireSourceDiscovery(std::vector<SourceEntry>* entries)
      : entries_(entries) {}

  PipeWireSourceDiscovery(const PipeWireSourceDiscovery&) = delete;
  PipeWireSourceDiscovery& operator=(const PipeWireSourceDiscovery&) = delete;

  ~PipeWireSourceDiscovery() { close(); }

  bool discover(char* error, uint32_t error_capacity) {
    plainroot::audio::internal::acquire_pipewire_runtime();
    initialized_ = true;

    loop_ = pw_thread_loop_new("plainroot-audio-source-list", nullptr);
    if (loop_ == nullptr) {
      set_error(error, error_capacity,
                "unable to create PipeWire source-discovery loop");
      return false;
    }
    context_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
    if (context_ == nullptr) {
      set_error(error, error_capacity,
                "unable to create PipeWire source-discovery context");
      return false;
    }
    core_ = pw_context_connect(context_, nullptr, 0);
    if (core_ == nullptr) {
      set_error(error, error_capacity,
                "unable to connect to PipeWire for source discovery");
      return false;
    }

    spa_zero(core_listener_);
    spa_zero(registry_listener_);
    if (pw_core_add_listener(core_, &core_listener_, &core_events(), this) < 0) {
      set_error(error, error_capacity,
                "unable to listen for PipeWire core events");
      return false;
    }
    core_listener_added_ = true;
    registry_ = pw_core_get_registry(core_, PW_VERSION_REGISTRY, 0);
    if (registry_ == nullptr) {
      set_error(error, error_capacity,
                "unable to obtain the PipeWire node registry");
      return false;
    }
    if (pw_registry_add_listener(registry_, &registry_listener_,
                                 &registry_events(), this) < 0) {
      set_error(error, error_capacity,
                "unable to listen for PipeWire node events");
      return false;
    }
    registry_listener_added_ = true;
    if (pw_thread_loop_start(loop_) < 0) {
      set_error(error, error_capacity,
                "unable to start PipeWire source-discovery loop");
      return false;
    }
    loop_started_ = true;

    pw_thread_loop_lock(loop_);
    expected_sequence_ = pw_core_sync(core_, PW_ID_CORE, 0);
    if (expected_sequence_ < 0) {
      pw_thread_loop_unlock(loop_);
      set_error(error, error_capacity,
                "unable to request PipeWire node snapshot");
      return false;
    }
    while (!sync_complete_ && !core_failed_) {
      const int result = pw_thread_loop_timed_wait(loop_, 5);
      if (result < 0 && !sync_complete_ && !core_failed_) {
        pw_thread_loop_unlock(loop_);
        set_error(error, error_capacity,
                  "timed out while enumerating PipeWire audio nodes");
        return false;
      }
    }
    const bool core_failed = core_failed_;
    pw_thread_loop_unlock(loop_);
    if (core_failed) {
      set_error(error, error_capacity,
                "PipeWire disconnected during audio node discovery");
      return false;
    }
    if (allocation_failed_) {
      set_error(error, error_capacity,
                "unable to allocate PipeWire source list");
      return false;
    }

    close();
    std::sort(entries_->begin(), entries_->end(),
              [](const SourceEntry& left, const SourceEntry& right) {
                if (left.kind != right.kind)
                  return left.kind ==
                         PLAINROOT_AUDIO_SOURCE_OUTPUT_MONITOR_NODE;
                if (left.display_name != right.display_name)
                  return left.display_name < right.display_name;
                return left.node_name < right.node_name;
              });
    return true;
  }

  bool allocation_failed() const noexcept { return allocation_failed_; }

 private:
  static const pw_core_events& core_events() {
    static const pw_core_events events = [] {
      pw_core_events value{};
      value.version = PW_VERSION_CORE_EVENTS;
      value.done = on_core_done;
      value.error = on_core_error;
      return value;
    }();
    return events;
  }

  static const pw_registry_events& registry_events() {
    static const pw_registry_events events = [] {
      pw_registry_events value{};
      value.version = PW_VERSION_REGISTRY_EVENTS;
      value.global = on_global;
      value.global_remove = on_global_remove;
      return value;
    }();
    return events;
  }

  static void on_core_done(void* data, uint32_t id, int sequence) {
    auto* self = static_cast<PipeWireSourceDiscovery*>(data);
    if (id == PW_ID_CORE && sequence == self->expected_sequence_) {
      self->sync_complete_ = true;
      pw_thread_loop_signal(self->loop_, false);
    }
  }

  static void on_core_error(void* data, uint32_t id, int, int,
                            const char*) {
    (void)id;
    auto* self = static_cast<PipeWireSourceDiscovery*>(data);
    self->core_failed_ = true;
    pw_thread_loop_signal(self->loop_, false);
  }

  static void on_global(void* data, uint32_t id, uint32_t, const char* type,
                        uint32_t, const spa_dict* properties) {
    auto* self = static_cast<PipeWireSourceDiscovery*>(data);
    if (type == nullptr || std::strcmp(type, PW_TYPE_INTERFACE_Node) != 0 ||
        properties == nullptr)
      return;

    const char* media_class = spa_dict_lookup(properties, PW_KEY_MEDIA_CLASS);
    plainroot_audio_source_kind kind;
    if (media_class != nullptr &&
        std::strcmp(media_class, "Audio/Source") == 0) {
      kind = PLAINROOT_AUDIO_SOURCE_INPUT_NODE;
    } else if (media_class != nullptr &&
               std::strcmp(media_class, "Audio/Sink") == 0) {
      kind = PLAINROOT_AUDIO_SOURCE_OUTPUT_MONITOR_NODE;
    } else {
      return;
    }

    const char* node_name = spa_dict_lookup(properties, PW_KEY_NODE_NAME);
    if (node_name == nullptr || node_name[0] == '\0') return;
    const char* display_name =
        spa_dict_lookup(properties, PW_KEY_NODE_DESCRIPTION);
    if (display_name == nullptr || display_name[0] == '\0')
      display_name = node_name;

    try {
      self->entries_->push_back(
          SourceEntry{id, kind, node_name, display_name});
    } catch (...) {
      self->allocation_failed_ = true;
    }
  }

  static void on_global_remove(void* data, uint32_t id) {
    auto* self = static_cast<PipeWireSourceDiscovery*>(data);
    const auto& entries = *self->entries_;
    const auto found = std::find_if(
        entries.begin(), entries.end(),
        [id](const SourceEntry& entry) { return entry.global_id == id; });
    if (found != entries.end()) self->entries_->erase(found);
  }

  void close() noexcept {
    if (loop_ != nullptr) {
      if (loop_started_) pw_thread_loop_lock(loop_);
      if (registry_ != nullptr) {
        if (registry_listener_added_)
          spa_hook_remove(&registry_listener_);
        registry_listener_added_ = false;
        pw_proxy_destroy(reinterpret_cast<pw_proxy*>(registry_));
        registry_ = nullptr;
      }
      if (core_ != nullptr) {
        if (core_listener_added_) spa_hook_remove(&core_listener_);
        core_listener_added_ = false;
        pw_core_disconnect(core_);
        core_ = nullptr;
      }
      if (loop_started_) {
        pw_thread_loop_unlock(loop_);
        pw_thread_loop_stop(loop_);
        loop_started_ = false;
      }
      if (context_ != nullptr) {
        pw_context_destroy(context_);
        context_ = nullptr;
      }
      pw_thread_loop_destroy(loop_);
      loop_ = nullptr;
    }
    if (initialized_) {
      plainroot::audio::internal::release_pipewire_runtime();
      initialized_ = false;
    }
  }

  std::vector<SourceEntry>* entries_ = nullptr;
  pw_thread_loop* loop_ = nullptr;
  pw_context* context_ = nullptr;
  pw_core* core_ = nullptr;
  pw_registry* registry_ = nullptr;
  spa_hook core_listener_{};
  spa_hook registry_listener_{};
  int expected_sequence_ = -1;
  bool sync_complete_ = false;
  bool core_failed_ = false;
  bool allocation_failed_ = false;
  bool loop_started_ = false;
  bool initialized_ = false;
  bool core_listener_added_ = false;
  bool registry_listener_added_ = false;
};

}  // namespace

struct plainroot_audio_source_list {
  std::vector<SourceEntry> entries;
};

extern "C" {

plainroot_audio_result plainroot_audio_source_list_discover_v1(
    plainroot_audio_source_list** sources, char* error,
    uint32_t error_capacity) {
  if (sources == nullptr) {
    set_error(error, error_capacity, "source-list output is null");
    return PLAINROOT_AUDIO_RESULT_INVALID_ARGUMENT;
  }
  *sources = nullptr;
  try {
    auto discovered = std::make_unique<plainroot_audio_source_list>();
    PipeWireSourceDiscovery discovery(&discovered->entries);
    if (!discovery.discover(error, error_capacity)) {
      return discovery.allocation_failed()
                 ? PLAINROOT_AUDIO_RESULT_OUT_OF_MEMORY
                 : PLAINROOT_AUDIO_RESULT_BACKEND_ERROR;
    }
    *sources = discovered.release();
    return PLAINROOT_AUDIO_RESULT_OK;
  } catch (const std::bad_alloc&) {
    set_error(error, error_capacity, "unable to allocate PipeWire source list");
    return PLAINROOT_AUDIO_RESULT_OUT_OF_MEMORY;
  } catch (...) {
    set_error(error, error_capacity,
              "unexpected error while discovering PipeWire sources");
    return PLAINROOT_AUDIO_RESULT_BACKEND_ERROR;
  }
}

uint32_t plainroot_audio_source_list_count_v1(
    const plainroot_audio_source_list* sources) {
  if (sources == nullptr ||
      sources->entries.size() > UINT32_MAX)
    return 0;
  return static_cast<uint32_t>(sources->entries.size());
}

plainroot_audio_result plainroot_audio_source_list_get_v1(
    const plainroot_audio_source_list* sources, uint32_t index,
    plainroot_audio_source_info_v1* source) {
  if (sources == nullptr || source == nullptr ||
      source->struct_size < sizeof(*source) || index >= sources->entries.size())
    return PLAINROOT_AUDIO_RESULT_INVALID_ARGUMENT;
  const auto& entry = sources->entries[index];
  *source = plainroot_audio_source_info_v1{
      sizeof(*source), entry.kind, entry.node_name.c_str(),
      entry.display_name.c_str()};
  return PLAINROOT_AUDIO_RESULT_OK;
}

void plainroot_audio_source_list_destroy_v1(
    plainroot_audio_source_list* sources) {
  delete sources;
}

}  // extern "C"
