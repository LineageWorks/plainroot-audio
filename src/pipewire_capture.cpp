#include "pipewire_capture.hpp"
#include "pipewire_runtime.hpp"

#include <pipewire/context.h>
#include <pipewire/core.h>
#include <pipewire/pipewire.h>
#include <pipewire/stream.h>
#include <pipewire/thread-loop.h>
#include <pipewire/loop.h>
#include <spa/param/audio/raw-utils.h>
#include <spa/param/audio/raw.h>
#include <spa/param/param.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sys/eventfd.h>
#include <unistd.h>

namespace plainroot::audio {

namespace {

constexpr unsigned int sample_rate = 48000;
constexpr unsigned int requested_channels = 2;
constexpr float silence_threshold = 0.0001F;

}  // namespace

PipeWireCapture::~PipeWireCapture() {
  stop();
  if (activity_fd_ >= 0) close(activity_fd_);
}

int PipeWireCapture::activity_fd() {
  if (activity_fd_ < 0 && !initialized_)
    activity_fd_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  return activity_fd_;
}

void PipeWireCapture::notify_activity() const {
  if (activity_fd_ >= 0) (void)eventfd_write(activity_fd_, 1);
}

bool PipeWireCapture::start(std::string* error) {
  if (initialized_) return true;
  stopping_.store(false, std::memory_order_release);
  std::string analyzer_error;
  if (spectrum_enabled_ && !analyzer_.initialize(&analyzer_error)) {
    if (error != nullptr) *error = analyzer_error;
    return false;
  }
  const auto spectrum_bins = spectrum_enabled_ ? analyzer_.bars() : 0;
  const auto spectrum_channels = spectrum_enabled_ ? analyzer_.channels() : 0;
  for (auto& snapshot : snapshots_) {
    snapshot.pcm.assign(max_pcm_frames * 2, 0.0F);
    snapshot.pcm_frames = 0;
    snapshot.pcm_channels = 0;
    snapshot.sample_rate = 0;
    snapshot.waveform.assign(waveform_samples, 0.0F);
    snapshot.spectrum.reserve(spectrum_bins * 2);
    snapshot.spectrum.assign(spectrum_bins * spectrum_channels, 0.0);
    snapshot.spectrum_channels = spectrum_channels;
    snapshot.sequence = 0;
    snapshot.timestamp_ns = 0;
    snapshot.silent = true;
    snapshot.underrun = false;
    snapshot.spectrum_settled = true;
  }
  published_snapshot_.store(0, std::memory_order_release);
  next_snapshot_ = 1;
  sequence_ = 0;
  quiet_frames_ = negotiated_rate_ / 4;
  underrun_.store(false, std::memory_order_release);
  internal::acquire_pipewire_runtime();
  pw_initialized_ = true;
  loop_ = pw_thread_loop_new("plainroot-audio", nullptr);
  if (loop_ == nullptr) {
    if (error != nullptr) *error = "unable to create PipeWire thread loop";
    internal::release_pipewire_runtime();
    pw_initialized_ = false;
    return false;
  }
  context_ = pw_context_new(pw_thread_loop_get_loop(loop_), nullptr, 0);
  if (context_ == nullptr) {
    if (error != nullptr) *error = "unable to create PipeWire context";
    stop();
    return false;
  }
  if (pw_thread_loop_start(loop_) < 0) {
    if (error != nullptr) *error = "unable to start PipeWire thread loop";
    stop();
    return false;
  }
  pw_thread_loop_lock(loop_);
  reconnect_source_ = pw_loop_add_event(
      pw_thread_loop_get_loop(loop_), on_reconnect_event, this);
  core_retry_ = pw_loop_add_timer(
      pw_thread_loop_get_loop(loop_), on_core_retry, this);
  const bool has_sources = reconnect_source_ != nullptr && core_retry_ != nullptr;
  const bool has_core = has_sources && connect_core();
  const bool connected = has_core && connect_stream(error);
  pw_thread_loop_unlock(loop_);
  if (!connected) {
    if (error != nullptr && !has_core)
      *error = has_sources ? "unable to connect to PipeWire" : "unable to schedule PipeWire reconnection";
    stop();
    return false;
  }
  initialized_ = true;
  log_state("PipeWire capture started");
  return true;
}

bool PipeWireCapture::connect_core() {
  core_ = pw_context_connect(context_, nullptr, 0);
  if (core_ == nullptr) return false;
  static const auto events = [] {
    pw_core_events callbacks{};
    callbacks.version = PW_VERSION_CORE_EVENTS;
    callbacks.error = on_core_error;
    return callbacks;
  }();
  spa_zero(core_listener_);
  pw_core_add_listener(core_, &core_listener_, &events, this);
  core_lost_ = false;
  return true;
}

void PipeWireCapture::disconnect_core() {
  if (stream_ != nullptr) {
    pw_stream_disconnect(stream_);
    pw_stream_destroy(stream_);
    stream_ = nullptr;
  }
  if (core_ != nullptr) {
    spa_hook_remove(&core_listener_);
    pw_core_disconnect(core_);
    core_ = nullptr;
  }
}

void PipeWireCapture::schedule_core_retry() {
  if (core_retry_ == nullptr) return;
  timespec delay{3, 0};
  pw_loop_update_timer(pw_thread_loop_get_loop(loop_), core_retry_, &delay, nullptr, false);
}

void PipeWireCapture::on_core_error(void* data, std::uint32_t id, int, int result,
                                    const char*) {
  auto* capture = static_cast<PipeWireCapture*>(data);
  if (id != PW_ID_CORE || (result != -EPIPE && result != -ECONNRESET && result != -ENOTCONN) ||
      capture->stopping_.load(std::memory_order_acquire) || capture->core_lost_)
    return;
  capture->core_lost_ = true;
  capture->streaming_.store(false, std::memory_order_release);
  capture->notify_activity();
  capture->schedule_core_retry();
}

void PipeWireCapture::on_core_retry(void* data, std::uint64_t) {
  auto* capture = static_cast<PipeWireCapture*>(data);
  if (capture->stopping_.load(std::memory_order_acquire)) return;
  capture->disconnect_core();
  std::string error;
  if (capture->connect_core() && capture->connect_stream(&error)) {
    capture->log_state("PipeWire transport reconnected");
  } else {
    capture->core_lost_ = true;
    capture->schedule_core_retry();
  }
}

bool PipeWireCapture::configure_spectrum(std::size_t sample_count, int autosens,
                                         double noise_reduction, int low_cutoff,
                                         int high_cutoff, std::string* error) {
  spectrum_enabled_ = sample_count != 0;
  return !spectrum_enabled_ ||
         analyzer_.configure(sample_count, autosens, noise_reduction,
                             low_cutoff, high_cutoff, error);
}

bool PipeWireCapture::configure_source(std::uint32_t kind,
                                       const char* node_name,
                                       std::string* error) {
  if (initialized_) {
    if (error != nullptr) *error = "audio source cannot change while capture is active";
    return false;
  }
  if (kind > 2 || ((kind == 1 || kind == 2) &&
                   (node_name == nullptr || node_name[0] == '\0'))) {
    if (error != nullptr) *error = "invalid PipeWire audio source options";
    return false;
  }
  source_kind_ = kind;
  source_node_name_ = node_name != nullptr ? node_name : "";
  return true;
}

bool PipeWireCapture::connect_stream(std::string* error) {
  pw_properties* properties = pw_properties_new(
      PW_KEY_MEDIA_TYPE, "Audio",
      PW_KEY_MEDIA_CATEGORY, "Capture",
      PW_KEY_MEDIA_ROLE, "DSP",
      PW_KEY_NODE_NAME, "plainroot-audio-capture",
      PW_KEY_NODE_LATENCY, "512/48000",
      nullptr);
  if (properties == nullptr) {
    if (error != nullptr) *error = "unable to create PipeWire stream properties";
    return false;
  }
  if (source_kind_ == 0 || source_kind_ == 2) {
    pw_properties_set(properties, PW_KEY_STREAM_CAPTURE_SINK, "true");
    pw_properties_set(properties, PW_KEY_STREAM_MONITOR, "true");
  }
  if (source_kind_ != 0)
    pw_properties_set(properties, PW_KEY_TARGET_OBJECT,
                      source_node_name_.c_str());
  stream_ = pw_stream_new(core_, "PlainrootDE audio capture", properties);
  if (stream_ == nullptr) {
    if (error != nullptr) *error = "unable to create PipeWire capture stream";
    return false;
  }
  static const pw_stream_events events = {
      PW_VERSION_STREAM_EVENTS,
      on_stream_destroy,
      on_stream_state_changed,
      nullptr,
      nullptr,
      on_stream_param_changed,
      nullptr,
      nullptr,
      on_stream_process,
      on_stream_drained,
      nullptr,
      nullptr,
  };
  spa_zero(stream_listener_);
  pw_stream_add_listener(stream_, &stream_listener_, &events, this);

  spa_audio_info_raw format{};
  format.format = SPA_AUDIO_FORMAT_F32;
  format.rate = sample_rate;
  format.channels = requested_channels;
  format.position[0] = SPA_AUDIO_CHANNEL_FL;
  format.position[1] = SPA_AUDIO_CHANNEL_FR;
  std::uint8_t pod_buffer[1024];
  spa_pod_builder builder = SPA_POD_BUILDER_INIT(pod_buffer, sizeof(pod_buffer));
  const spa_pod* params[] = {
      spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &format),
  };
  const int result = pw_stream_connect(
      stream_, PW_DIRECTION_INPUT, PW_ID_ANY,
      static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT |
                                   PW_STREAM_FLAG_MAP_BUFFERS),
      params, 1);
  if (result < 0) {
    if (error != nullptr)
      *error = "unable to connect PipeWire capture stream: " +
               std::string(std::strerror(-result));
    return false;
  }
  return true;
}

void PipeWireCapture::stop() {
  stopping_.store(true, std::memory_order_release);
  if (streaming_.exchange(false, std::memory_order_acq_rel))
    notify_activity();
  if (loop_ != nullptr) {
    pw_thread_loop_lock(loop_);
    disconnect_core();
    if (reconnect_source_ != nullptr) {
      pw_loop_destroy_source(pw_thread_loop_get_loop(loop_), reconnect_source_);
      reconnect_source_ = nullptr;
    }
    if (core_retry_ != nullptr) {
      pw_loop_destroy_source(pw_thread_loop_get_loop(loop_), core_retry_);
      core_retry_ = nullptr;
    }
    pw_thread_loop_unlock(loop_);
  }
  if (loop_ != nullptr) {
    pw_thread_loop_stop(loop_);
    if (context_ != nullptr) {
      pw_context_destroy(context_);
      context_ = nullptr;
    }
    pw_thread_loop_destroy(loop_);
    loop_ = nullptr;
  }
  if (initialized_) log_state("PipeWire capture stopped");
  initialized_ = false;
  if (pw_initialized_) {
    internal::release_pipewire_runtime();
    pw_initialized_ = false;
  }
}

void PipeWireCapture::on_stream_destroy(void* data) {
  auto* capture = static_cast<PipeWireCapture*>(data);
  capture->stream_ = nullptr;
}

void PipeWireCapture::on_stream_state_changed(void* data,
                                              enum pw_stream_state old_state,
                                              enum pw_stream_state state,
                                              const char* error) {
  auto* capture = static_cast<PipeWireCapture*>(data);
  (void)old_state;
  const bool streaming = state == PW_STREAM_STATE_STREAMING;
  if (capture->streaming_.exchange(streaming, std::memory_order_acq_rel) != streaming)
    capture->notify_activity();
  if (state != PW_STREAM_STATE_STREAMING)
    capture->underrun_.store(true, std::memory_order_release);
  if (capture->debug_) {
    std::fprintf(stderr, "plainroot-audio: debug: PipeWire capture state: %s",
                 pw_stream_state_as_string(state));
    if (error != nullptr) std::fprintf(stderr, " (%s)", error);
    std::fputc('\n', stderr);
  }
  if (!capture->stopping_.load(std::memory_order_acquire) &&
      (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) &&
      capture->reconnect_source_ != nullptr)
    pw_loop_signal_event(pw_thread_loop_get_loop(capture->loop_),
                         capture->reconnect_source_);
}

void PipeWireCapture::on_stream_param_changed(void* data, std::uint32_t id,
                                              const struct spa_pod* param) {
  if (id == SPA_PARAM_Format && param != nullptr)
    static_cast<PipeWireCapture*>(data)->handle_format(param);
}

void PipeWireCapture::on_stream_process(void* data) {
  static_cast<PipeWireCapture*>(data)->process();
}

void PipeWireCapture::on_stream_drained(void* data) {
  (void)data;
}

void PipeWireCapture::on_reconnect_event(void* data, std::uint64_t count) {
  (void)count;
  auto* capture = static_cast<PipeWireCapture*>(data);
  if (capture->stopping_.load(std::memory_order_acquire) || capture->core_lost_) return;
  if (capture->stream_ != nullptr) {
    pw_stream_disconnect(capture->stream_);
    pw_stream_destroy(capture->stream_);
    capture->stream_ = nullptr;
  }
  std::string error;
  if (!capture->connect_stream(&error)) {
    capture->streaming_.store(false, std::memory_order_release);
    if (capture->debug_)
      std::fprintf(stderr, "plainroot-audio: debug: PipeWire reconnect failed: %s\n",
                   error.c_str());
    return;
  }
  capture->log_state("PipeWire capture reconnected");
}

void PipeWireCapture::handle_format(const struct spa_pod* param) {
  spa_audio_info_raw format{};
  if (spa_format_audio_raw_parse(param, &format) < 0) return;
  if (format.format != SPA_AUDIO_FORMAT_F32 || format.channels == 0 ||
      format.channels > 2 || format.rate == 0) {
    if (debug_)
      std::fprintf(stderr,
                   "plainroot-audio: debug: unsupported PipeWire audio format\n");
    return;
  }
  if (format.rate == negotiated_rate_ &&
      format.channels == negotiated_channels_)
    return;
  std::string error;
  if (spectrum_enabled_ &&
      !analyzer_.reconfigure(format.rate, static_cast<int>(format.channels), &error)) {
    if (debug_)
      std::fprintf(stderr, "plainroot-audio: debug: Cava reconfigure failed: %s\n",
                   error.c_str());
    return;
  }
  negotiated_rate_ = format.rate;
  negotiated_channels_ = format.channels;
  quiet_frames_ = negotiated_rate_ / 4;
  if (debug_)
    std::fprintf(stderr, "plainroot-audio: debug: PipeWire format changed: %u Hz, %u channel(s)\n",
                 negotiated_rate_, negotiated_channels_);
}

void PipeWireCapture::process() {
  pw_buffer* buffer = pw_stream_dequeue_buffer(stream_);
  if (buffer == nullptr) return;
  if (buffer->buffer == nullptr || buffer->buffer->n_datas == 0) {
    pw_stream_queue_buffer(stream_, buffer);
    return;
  }
  spa_data& data = buffer->buffer->datas[0];
  if (data.data == nullptr || data.chunk == nullptr) {
    pw_stream_queue_buffer(stream_, buffer);
    return;
  }
  const std::size_t sample_stride = sizeof(float) * negotiated_channels_;
  const std::size_t stride = data.chunk->stride > 0
                                 ? static_cast<std::size_t>(data.chunk->stride)
                                 : sample_stride;
  const std::size_t data_offset = std::min<std::size_t>(
      data.chunk->offset, data.maxsize);
  const std::size_t available_bytes = std::min<std::size_t>(
      data.chunk->size, data.maxsize - data_offset);
  const auto* source = static_cast<const std::byte*>(data.data) + data_offset;
  if (stride < sample_stride) {
    if (debug_)
      std::fprintf(stderr, "plainroot-audio: debug: invalid PipeWire audio stride\n");
    pw_stream_queue_buffer(stream_, buffer);
    return;
  }
  const std::size_t available = available_bytes / stride;
  if (available == 0) {
    underrun_.store(true, std::memory_order_release);
    publish_snapshot(nullptr, 0, buffer->time, true,
                     activity_fd_ >= 0 && quiet_frames_ >= negotiated_rate_ / 4);
    pw_stream_queue_buffer(stream_, buffer);
    return;
  }
  underrun_.store(false, std::memory_order_release);
  std::size_t offset = 0;
  while (offset < available) {
    const auto count = std::min(max_pcm_frames, available - offset);
    const auto* chunk = source + offset * stride;
    if (stride == sample_stride) {
      std::memcpy(conversion_buffer_.data(), chunk, count * sample_stride);
    } else {
      for (std::size_t frame = 0; frame < count; ++frame)
        std::memcpy(conversion_buffer_.data() + frame * negotiated_channels_,
                    chunk + frame * stride, sample_stride);
    }
    const std::span samples(conversion_buffer_.data(), count * negotiated_channels_);
    const bool silent = std::ranges::none_of(samples, [](float value) {
      return std::abs(value) >= silence_threshold;
    });
    const auto tail_frames = static_cast<std::size_t>(negotiated_rate_ / 4);
    quiet_frames_ = silent ? std::min(quiet_frames_ + count, tail_frames) : 0;
    const bool spectrum_settled = activity_fd_ >= 0 && quiet_frames_ >= tail_frames;
    if (spectrum_enabled_ && !spectrum_settled) analyzer_.process(samples);
    publish_snapshot(samples.data(), count, buffer->time, silent, spectrum_settled);
    offset += count;
  }
  pw_stream_queue_buffer(stream_, buffer);
}

void PipeWireCapture::publish_snapshot(const float* samples, std::size_t frames,
                                       std::uint64_t timestamp_ns, bool silent,
                                       bool spectrum_settled) {
  const unsigned int current = published_snapshot_.load(std::memory_order_acquire);
  unsigned int next = snapshot_count;
  for (unsigned int offset = 0; offset < snapshot_count; ++offset) {
    const unsigned int candidate = (next_snapshot_ + offset) % snapshot_count;
    if (candidate == current) continue;
    std::uint32_t expected = 0;
    if (snapshot_readers_[candidate].compare_exchange_strong(
            expected, snapshot_writer, std::memory_order_acquire,
            std::memory_order_relaxed)) {
      next = candidate;
      break;
    }
  }
  // Never wait in PipeWire's real-time callback. With three slots, a reader
  // holding an older snapshot still leaves a writable slot in normal use.
  if (next == snapshot_count) return;
  const bool was_silent = snapshots_[current].silent;
  auto& snapshot = snapshots_[next];
  snapshot.pcm_frames = static_cast<std::uint32_t>(
      std::min(frames, max_pcm_frames));
  snapshot.pcm_channels = negotiated_channels_;
  snapshot.sample_rate = negotiated_rate_;
  const std::size_t pcm_values =
      static_cast<std::size_t>(snapshot.pcm_frames) * negotiated_channels_;
  if (samples != nullptr && pcm_values > 0)
    std::copy_n(samples, pcm_values, snapshot.pcm.begin());
  const auto spectrum_channels = spectrum_enabled_ ? analyzer_.channels() : 0;
  const std::size_t spectrum_size = analyzer_.bars() * spectrum_channels;
  if (snapshot.spectrum.size() != spectrum_size)
    snapshot.spectrum.resize(spectrum_size);
  snapshot.spectrum_channels = spectrum_channels;
  const std::size_t count = std::min(frames, waveform_samples);
  if (count > 0 && negotiated_channels_ == 1) {
    std::copy_n(samples, count, snapshot.waveform.begin());
  } else {
    for (std::size_t frame = 0; frame < count; ++frame)
      snapshot.waveform[frame] = (samples[2 * frame] + samples[2 * frame + 1]) * 0.5F;
  }
  std::fill(snapshot.waveform.begin() + count, snapshot.waveform.end(), 0.0F);
  if (spectrum_enabled_ && spectrum_settled) {
    if (!snapshot.spectrum_settled)
      std::fill(snapshot.spectrum.begin(), snapshot.spectrum.end(), 0.0);
  } else if (spectrum_enabled_) {
    analyzer_.copy_latest(snapshot.spectrum);
  }
  snapshot.spectrum_settled = spectrum_settled;
  snapshot.sequence = ++sequence_;
  snapshot.timestamp_ns = timestamp_ns;
  snapshot.silent = silent;
  snapshot.underrun = underrun_.load(std::memory_order_acquire);
  snapshot_readers_[next].store(0, std::memory_order_release);
  published_snapshot_.store(next, std::memory_order_release);
  next_snapshot_ = (next + 1) % snapshot_count;
  if (!snapshot.silent || !was_silent) notify_activity();
}

plainroot_audio_result PipeWireCapture::read(
    float* pcm, std::uint32_t pcm_capacity,
    float* waveform, std::uint32_t waveform_capacity,
    double* spectrum, std::uint32_t spectrum_capacity,
    plainroot_audio_snapshot_v1& metadata) const {
  for (;;) {
    const unsigned int current = published_snapshot_.load(std::memory_order_acquire);
    auto state = snapshot_readers_[current].load(std::memory_order_relaxed);
    if ((state & snapshot_writer) != 0 || state == snapshot_writer - 1) continue;
    if (!snapshot_readers_[current].compare_exchange_weak(
            state, state + 1, std::memory_order_acquire,
            std::memory_order_relaxed))
      continue;
    if (published_snapshot_.load(std::memory_order_acquire) != current) {
      snapshot_readers_[current].fetch_sub(1, std::memory_order_release);
      continue;
    }
    const auto& frame = snapshots_[current];
    const auto required_pcm = static_cast<std::size_t>(frame.pcm_frames) *
                              frame.pcm_channels;
    metadata.waveform_frames = static_cast<std::uint32_t>(frame.waveform.size());
    metadata.pcm_frames = frame.pcm_frames;
    metadata.pcm_channels = frame.pcm_channels;
    metadata.sample_rate = frame.sample_rate;
    metadata.spectrum_bins = frame.spectrum_channels != 0
        ? static_cast<std::uint32_t>(frame.spectrum.size() / frame.spectrum_channels)
        : 0;
    metadata.spectrum_channels = frame.spectrum_channels;
    metadata.sequence = frame.sequence;
    metadata.timestamp_ns = frame.timestamp_ns;
    metadata.is_streaming = streaming();
    metadata.is_silent = frame.silent;
    metadata.has_underrun = frame.underrun;
    const bool fits = (pcm == nullptr || pcm_capacity >= required_pcm) &&
                      (waveform == nullptr || waveform_capacity >= frame.waveform.size()) &&
                      (spectrum == nullptr || spectrum_capacity >= frame.spectrum.size());
    if (fits) {
      if (pcm != nullptr) std::copy_n(frame.pcm.begin(), required_pcm, pcm);
      if (waveform != nullptr) std::copy(frame.waveform.begin(), frame.waveform.end(), waveform);
      if (spectrum != nullptr) std::copy(frame.spectrum.begin(), frame.spectrum.end(), spectrum);
    }
    snapshot_readers_[current].fetch_sub(1, std::memory_order_release);
    return fits ? PLAINROOT_AUDIO_RESULT_OK : PLAINROOT_AUDIO_RESULT_BUFFER_TOO_SMALL;
  }
}

void PipeWireCapture::log_state(const char* message) const {
  if (debug_) std::fprintf(stderr, "plainroot-audio: debug: %s\n", message);
}

}  // namespace plainroot::audio
