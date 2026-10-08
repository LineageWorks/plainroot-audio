#include <lattice/audio/audio.h>

#include "pipewire_capture.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <exception>
#include <memory>
#include <new>
#include <string>

struct lattice_audio_capture {
  lattice::audio::PipeWireCapture implementation;
};

namespace {

void set_error(char* destination, std::uint32_t capacity,
               const std::string& message) noexcept {
  if (destination == nullptr || capacity == 0) return;
  std::snprintf(destination, capacity, "%s", message.c_str());
}

bool valid_options(const lattice_audio_options_v1* options) noexcept {
  return options != nullptr && options->struct_size >= sizeof(*options) &&
      options->abi_version == LATTICE_AUDIO_ABI_VERSION &&
      options->source_kind >= LATTICE_AUDIO_SOURCE_DEFAULT_OUTPUT_MONITOR &&
      options->source_kind <= LATTICE_AUDIO_SOURCE_OUTPUT_MONITOR_NODE &&
      ((options->source_kind == LATTICE_AUDIO_SOURCE_DEFAULT_OUTPUT_MONITOR) ||
       (options->source_node_name != nullptr &&
        options->source_node_name[0] != '\0')) &&
      options->spectrum_bins > 0 &&
      options->spectrum_bins <= LATTICE_AUDIO_MAX_SPECTRUM_BINS &&
      options->autosensitivity <= 1 && options->low_cutoff_hz > 0 &&
      options->high_cutoff_hz > options->low_cutoff_hz &&
      options->high_cutoff_hz <= 24000 &&
      std::isfinite(options->noise_reduction) &&
      options->noise_reduction >= 0.0 && options->noise_reduction <= 1.0;
}

}  // namespace

extern "C" {

lattice_audio_result lattice_audio_options_default_v1(
    lattice_audio_options_v1* options) {
  if (options == nullptr) return LATTICE_AUDIO_RESULT_INVALID_ARGUMENT;
  *options = lattice_audio_options_v1{
      sizeof(lattice_audio_options_v1), LATTICE_AUDIO_ABI_VERSION,
      LATTICE_AUDIO_SOURCE_DEFAULT_OUTPUT_MONITOR, nullptr, 2048, 1, 0.35,
      50, 10000};
  return LATTICE_AUDIO_RESULT_OK;
}

lattice_audio_result lattice_audio_capture_create_v1(
    const lattice_audio_options_v1* options, lattice_audio_capture** capture,
    char* error, uint32_t error_capacity) {
  if (capture == nullptr || !valid_options(options))
    return LATTICE_AUDIO_RESULT_INVALID_ARGUMENT;
  *capture = nullptr;
  try {
    auto instance = std::make_unique<lattice_audio_capture>();
    std::string message;
    if (!instance->implementation.configure_source(
            static_cast<uint32_t>(options->source_kind),
            options->source_node_name, &message) ||
        !instance->implementation.configure_spectrum(
            options->spectrum_bins, static_cast<int>(options->autosensitivity),
            options->noise_reduction, static_cast<int>(options->low_cutoff_hz),
            static_cast<int>(options->high_cutoff_hz), &message)) {
      set_error(error, error_capacity, message);
      return LATTICE_AUDIO_RESULT_INVALID_ARGUMENT;
    }
    *capture = instance.release();
    return LATTICE_AUDIO_RESULT_OK;
  } catch (const std::bad_alloc&) {
    set_error(error, error_capacity, "unable to allocate audio capture");
    return LATTICE_AUDIO_RESULT_OUT_OF_MEMORY;
  } catch (const std::exception& exception) {
    set_error(error, error_capacity, exception.what());
    return LATTICE_AUDIO_RESULT_BACKEND_ERROR;
  }
}

void lattice_audio_capture_set_debug_v1(lattice_audio_capture* capture,
                                         uint32_t enabled) {
  if (capture != nullptr) capture->implementation.set_debug(enabled != 0);
}

lattice_audio_result lattice_audio_capture_start_v1(
    lattice_audio_capture* capture, char* error, uint32_t error_capacity) {
  if (capture == nullptr) return LATTICE_AUDIO_RESULT_INVALID_ARGUMENT;
  try {
    std::string message;
    if (!capture->implementation.start(&message)) {
      set_error(error, error_capacity, message);
      return LATTICE_AUDIO_RESULT_BACKEND_ERROR;
    }
    return LATTICE_AUDIO_RESULT_OK;
  } catch (const std::bad_alloc&) {
    set_error(error, error_capacity, "unable to allocate audio capture buffers");
    return LATTICE_AUDIO_RESULT_OUT_OF_MEMORY;
  } catch (const std::exception& exception) {
    set_error(error, error_capacity, exception.what());
    return LATTICE_AUDIO_RESULT_BACKEND_ERROR;
  }
}

void lattice_audio_capture_stop_v1(lattice_audio_capture* capture) {
  if (capture != nullptr) capture->implementation.stop();
}

void lattice_audio_capture_destroy_v1(lattice_audio_capture* capture) {
  delete capture;
}

lattice_audio_result lattice_audio_capture_read_v1(
    lattice_audio_capture* capture, float* pcm, uint32_t pcm_capacity,
    float* waveform, uint32_t waveform_capacity,
    double* spectrum, uint32_t spectrum_capacity,
    lattice_audio_snapshot_v1* snapshot) {
  if (capture == nullptr || snapshot == nullptr ||
      snapshot->struct_size < sizeof(*snapshot))
    return LATTICE_AUDIO_RESULT_INVALID_ARGUMENT;
  if (!capture->implementation.started())
    return LATTICE_AUDIO_RESULT_NOT_STARTED;
  try {
    const auto frame = capture->implementation.latest_snapshot();
    const auto spectrum_bins = capture->implementation.spectrum_bins();
    const auto required_spectrum = spectrum_bins * frame.spectrum_channels;
    const auto required_pcm = static_cast<std::size_t>(frame.pcm_frames) *
                              frame.pcm_channels;
    snapshot->waveform_frames = static_cast<uint32_t>(frame.waveform.size());
    snapshot->pcm_frames = frame.pcm_frames;
    snapshot->pcm_channels = frame.pcm_channels;
    snapshot->sample_rate = frame.sample_rate;
    snapshot->spectrum_bins = static_cast<uint32_t>(spectrum_bins);
    snapshot->spectrum_channels = frame.spectrum_channels;
    snapshot->sequence = frame.sequence;
    snapshot->timestamp_ns = frame.timestamp_ns;
    snapshot->is_streaming = capture->implementation.streaming() ? 1u : 0u;
    snapshot->is_silent = frame.silent ? 1u : 0u;
    snapshot->has_underrun = frame.underrun ? 1u : 0u;
    if ((pcm != nullptr && pcm_capacity < required_pcm) ||
        (waveform != nullptr && waveform_capacity < frame.waveform.size()) ||
        (spectrum != nullptr && spectrum_capacity < required_spectrum))
      return LATTICE_AUDIO_RESULT_BUFFER_TOO_SMALL;
    if (pcm != nullptr)
      std::copy_n(frame.pcm.begin(), required_pcm, pcm);
    if (waveform != nullptr)
      std::copy(frame.waveform.begin(), frame.waveform.end(), waveform);
    if (spectrum != nullptr)
      std::copy(frame.spectrum.begin(), frame.spectrum.end(), spectrum);
    return LATTICE_AUDIO_RESULT_OK;
  } catch (const std::bad_alloc&) {
    return LATTICE_AUDIO_RESULT_OUT_OF_MEMORY;
  } catch (...) {
    return LATTICE_AUDIO_RESULT_BACKEND_ERROR;
  }
}

}  // extern "C"
