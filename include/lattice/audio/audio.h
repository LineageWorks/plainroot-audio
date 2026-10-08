#ifndef LATTICE_AUDIO_AUDIO_H
#define LATTICE_AUDIO_AUDIO_H

#include <stdint.h>

#if defined(_WIN32)
#  if defined(LATTICE_AUDIO_BUILD)
#    define LATTICE_AUDIO_API __declspec(dllexport)
#  else
#    define LATTICE_AUDIO_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__)
#  define LATTICE_AUDIO_API __attribute__((visibility("default")))
#else
#  define LATTICE_AUDIO_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define LATTICE_AUDIO_ABI_VERSION 1u
#define LATTICE_AUDIO_WAVEFORM_FRAMES 512u
#define LATTICE_AUDIO_MAX_SPECTRUM_BINS 2048u
#define LATTICE_AUDIO_MAX_PCM_FRAMES 4096u

typedef struct lattice_audio_capture lattice_audio_capture;

typedef enum lattice_audio_result {
  LATTICE_AUDIO_RESULT_OK = 0,
  LATTICE_AUDIO_RESULT_INVALID_ARGUMENT = 1,
  LATTICE_AUDIO_RESULT_OUT_OF_MEMORY = 2,
  LATTICE_AUDIO_RESULT_BACKEND_ERROR = 3,
  LATTICE_AUDIO_RESULT_BUFFER_TOO_SMALL = 4,
  LATTICE_AUDIO_RESULT_NOT_STARTED = 5
} lattice_audio_result;

typedef enum lattice_audio_source_kind {
  LATTICE_AUDIO_SOURCE_DEFAULT_OUTPUT_MONITOR = 0,
  LATTICE_AUDIO_SOURCE_INPUT_NODE = 1,
  LATTICE_AUDIO_SOURCE_OUTPUT_MONITOR_NODE = 2
} lattice_audio_source_kind;

typedef struct lattice_audio_options_v1 {
  uint32_t struct_size;
  uint32_t abi_version;
  lattice_audio_source_kind source_kind;
  const char* source_node_name;
  uint32_t spectrum_bins;
  uint32_t autosensitivity;
  double noise_reduction;
  uint32_t low_cutoff_hz;
  uint32_t high_cutoff_hz;
} lattice_audio_options_v1;

typedef struct lattice_audio_snapshot_v1 {
  uint32_t struct_size;
  uint32_t waveform_frames;
  uint32_t pcm_frames;
  uint32_t pcm_channels;
  uint32_t sample_rate;
  uint32_t spectrum_bins;
  uint32_t spectrum_channels;
  uint64_t sequence;
  uint64_t timestamp_ns;
  uint32_t is_streaming;
  uint32_t is_silent;
  uint32_t has_underrun;
} lattice_audio_snapshot_v1;

LATTICE_AUDIO_API lattice_audio_result
lattice_audio_options_default_v1(lattice_audio_options_v1* options);

LATTICE_AUDIO_API lattice_audio_result
lattice_audio_capture_create_v1(const lattice_audio_options_v1* options,
                                lattice_audio_capture** capture,
                                char* error, uint32_t error_capacity);

LATTICE_AUDIO_API void
lattice_audio_capture_set_debug_v1(lattice_audio_capture* capture,
                                   uint32_t enabled);

LATTICE_AUDIO_API lattice_audio_result
lattice_audio_capture_start_v1(lattice_audio_capture* capture,
                               char* error, uint32_t error_capacity);

LATTICE_AUDIO_API void
lattice_audio_capture_stop_v1(lattice_audio_capture* capture);

LATTICE_AUDIO_API void
lattice_audio_capture_destroy_v1(lattice_audio_capture* capture);

/* Set snapshot->struct_size to sizeof(*snapshot) before calling. */
/* Copies the latest interleaved PCM chunk, mono waveform, and channel spectra
 * into caller buffers. Any destination may be NULL to skip that data. On
 * BUFFER_TOO_SMALL, snapshot contains the required capacities. */
LATTICE_AUDIO_API lattice_audio_result
lattice_audio_capture_read_v1(lattice_audio_capture* capture,
                              float* pcm, uint32_t pcm_capacity,
                              float* waveform, uint32_t waveform_capacity,
                              double* spectrum, uint32_t spectrum_capacity,
                              lattice_audio_snapshot_v1* snapshot);

#ifdef __cplusplus
}
#endif

#endif
