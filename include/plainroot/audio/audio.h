#ifndef PLAINROOT_AUDIO_AUDIO_H
#define PLAINROOT_AUDIO_AUDIO_H

#include <stdint.h>

#if defined(_WIN32)
#  if defined(PLAINROOT_AUDIO_BUILD)
#    define PLAINROOT_AUDIO_API __declspec(dllexport)
#  else
#    define PLAINROOT_AUDIO_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__)
#  define PLAINROOT_AUDIO_API __attribute__((visibility("default")))
#else
#  define PLAINROOT_AUDIO_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define PLAINROOT_AUDIO_ABI_VERSION 1u
#define PLAINROOT_AUDIO_WAVEFORM_FRAMES 512u
#define PLAINROOT_AUDIO_MAX_SPECTRUM_BINS 2048u
#define PLAINROOT_AUDIO_MAX_PCM_FRAMES 4096u

typedef struct plainroot_audio_capture plainroot_audio_capture;
typedef struct plainroot_audio_source_list plainroot_audio_source_list;

typedef enum plainroot_audio_result {
  PLAINROOT_AUDIO_RESULT_OK = 0,
  PLAINROOT_AUDIO_RESULT_INVALID_ARGUMENT = 1,
  PLAINROOT_AUDIO_RESULT_OUT_OF_MEMORY = 2,
  PLAINROOT_AUDIO_RESULT_BACKEND_ERROR = 3,
  PLAINROOT_AUDIO_RESULT_BUFFER_TOO_SMALL = 4,
  PLAINROOT_AUDIO_RESULT_NOT_STARTED = 5
} plainroot_audio_result;

typedef enum plainroot_audio_source_kind {
  PLAINROOT_AUDIO_SOURCE_DEFAULT_OUTPUT_MONITOR = 0,
  PLAINROOT_AUDIO_SOURCE_INPUT_NODE = 1,
  PLAINROOT_AUDIO_SOURCE_OUTPUT_MONITOR_NODE = 2
} plainroot_audio_source_kind;

typedef struct plainroot_audio_source_info_v1 {
  uint32_t struct_size;
  plainroot_audio_source_kind kind;
  const char* node_name;
  const char* display_name;
} plainroot_audio_source_info_v1;

typedef struct plainroot_audio_options_v1 {
  uint32_t struct_size;
  uint32_t abi_version;
  plainroot_audio_source_kind source_kind;
  const char* source_node_name;
  uint32_t spectrum_bins; /* Zero requests PCM and waveform without analysis. */
  uint32_t autosensitivity;
  double noise_reduction;
  uint32_t low_cutoff_hz;
  uint32_t high_cutoff_hz;
} plainroot_audio_options_v1;

typedef struct plainroot_audio_snapshot_v1 {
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
} plainroot_audio_snapshot_v1;

PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_options_default_v1(plainroot_audio_options_v1* options);

/* Discover explicit PipeWire input and output-monitor nodes. The system
 * default output monitor is represented by
 * PLAINROOT_AUDIO_SOURCE_DEFAULT_OUTPUT_MONITOR in capture options and is not
 * included in this list. Source strings are borrowed from the list and remain
 * valid until it is destroyed. node_name is the PipeWire node.name accepted by
 * capture options; display_name is a user-facing PipeWire description with
 * node_name as fallback. This is a snapshot: a source may disappear after
 * discovery, so capture can still fail if it is no longer available. */
PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_source_list_discover_v1(
    plainroot_audio_source_list** sources, char* error,
    uint32_t error_capacity);

PLAINROOT_AUDIO_API uint32_t
plainroot_audio_source_list_count_v1(
    const plainroot_audio_source_list* sources);

/* Set source->struct_size before calling. Returned string pointers are
 * borrowed from sources and must not be freed by the caller. */
PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_source_list_get_v1(
    const plainroot_audio_source_list* sources, uint32_t index,
    plainroot_audio_source_info_v1* source);

PLAINROOT_AUDIO_API void
plainroot_audio_source_list_destroy_v1(plainroot_audio_source_list* sources);

PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_capture_create_v1(const plainroot_audio_options_v1* options,
                                plainroot_audio_capture** capture,
                                char* error, uint32_t error_capacity);

PLAINROOT_AUDIO_API void
plainroot_audio_capture_set_debug_v1(plainroot_audio_capture* capture,
                                   uint32_t enabled);

PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_capture_start_v1(plainroot_audio_capture* capture,
                               char* error, uint32_t error_capacity);

PLAINROOT_AUDIO_API void
plainroot_audio_capture_stop_v1(plainroot_audio_capture* capture);

PLAINROOT_AUDIO_API void
plainroot_audio_capture_destroy_v1(plainroot_audio_capture* capture);

/* Call before starting capture to opt in to a pollable Linux eventfd.
 * The descriptor remains owned by capture until destroy. Drain it before
 * reading the latest snapshot. Activity notifications coalesce and cover
 * non-silent snapshots, transitions to silence, and stream state changes.
 * Spectrum analysis sleeps during settled silence and resumes on audio. */
PLAINROOT_AUDIO_API int
plainroot_audio_capture_activity_fd_v1(plainroot_audio_capture* capture);

/* Set snapshot->struct_size to sizeof(*snapshot) before calling. */
/* Copies the latest interleaved PCM chunk, mono waveform, and channel spectra
 * into caller buffers. Any destination may be NULL to skip that data. On
 * BUFFER_TOO_SMALL, snapshot contains the required capacities. Without
 * spectrum analysis, spectrum_bins and spectrum_channels are both zero. */
PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_capture_read_v1(plainroot_audio_capture* capture,
                              float* pcm, uint32_t pcm_capacity,
                              float* waveform, uint32_t waveform_capacity,
                              double* spectrum, uint32_t spectrum_capacity,
                              plainroot_audio_snapshot_v1* snapshot);

#ifdef __cplusplus
}
#endif

#endif
