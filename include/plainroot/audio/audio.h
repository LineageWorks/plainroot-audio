/**
 * @file
 * @brief PipeWire source discovery, capture lifecycle, and PCM, waveform, and Cava spectrum snapshots.
 *
 * Initialize options before creating capture. Start the capture before reading
 * snapshots, and stop or destroy it when the consumer no longer needs samples.
 * Read capacities count scalar samples or spectrum values rather than bytes.
 */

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

/** One discovered PipeWire node with names borrowed from its source list. */
typedef struct plainroot_audio_source_info_v1 {
  uint32_t struct_size;
  plainroot_audio_source_kind kind;
  const char* node_name;
  const char* display_name;
} plainroot_audio_source_info_v1;

/** Capture source and Cava analyzer configuration. Initialize with
 * plainroot_audio_options_default_v1() before changing individual options. */
typedef struct plainroot_audio_options_v1 {
  uint32_t struct_size;
  uint32_t abi_version;
  plainroot_audio_source_kind source_kind;
  const char* source_node_name; /**< PipeWire node.name for an explicit source. */
  uint32_t spectrum_bins; /**< Zero requests PCM and waveform without analysis. */
  uint32_t autosensitivity;
  double noise_reduction;
  uint32_t low_cutoff_hz;
  uint32_t high_cutoff_hz;
} plainroot_audio_options_v1;

/** Metadata and element counts for the buffers returned by a capture read. */
typedef struct plainroot_audio_snapshot_v1 {
  uint32_t struct_size;
  uint32_t waveform_frames;
  uint32_t pcm_frames;
  uint32_t pcm_channels;
  uint32_t sample_rate; /**< Sample rate in hertz. */
  uint32_t spectrum_bins;
  uint32_t spectrum_channels;
  uint64_t sequence;
  uint64_t timestamp_ns;
  uint32_t is_streaming;
  uint32_t is_silent;
  uint32_t has_underrun;
} plainroot_audio_snapshot_v1;

/** Initialize the structure size, ABI version, and default monitor and spectrum settings. */
PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_options_default_v1(plainroot_audio_options_v1* options);

/** Discover explicit PipeWire input and output-monitor nodes. The system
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

/** Return the number of entries in a discovered source snapshot. */
PLAINROOT_AUDIO_API uint32_t
plainroot_audio_source_list_count_v1(
    const plainroot_audio_source_list* sources);

/** Set source->struct_size before calling. Returned string pointers are
 * borrowed from sources and must not be freed by the caller. */
PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_source_list_get_v1(
    const plainroot_audio_source_list* sources, uint32_t index,
    plainroot_audio_source_info_v1* source);

/** Release a source snapshot and invalidate all names borrowed from it. */
PLAINROOT_AUDIO_API void
plainroot_audio_source_list_destroy_v1(plainroot_audio_source_list* sources);

/** Validate options and create an owned, stopped capture.
 * @param[in] options Initialized options. An explicit source needs its node name.
 * @param[out] capture Receives the owned handle on success.
 * @param[out] error Optional buffer for a diagnostic string.
 * @param[in] error_capacity Size of the optional error buffer in bytes.
 * @see plainroot_audio_capture_start_v1(), plainroot_audio_capture_destroy_v1()
 */
PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_capture_create_v1(const plainroot_audio_options_v1* options,
                                plainroot_audio_capture** capture,
                                char* error, uint32_t error_capacity);

/** Enable or disable diagnostic logging for this capture. */
PLAINROOT_AUDIO_API void
plainroot_audio_capture_set_debug_v1(plainroot_audio_capture* capture,
                                   uint32_t enabled);

/** Start the PipeWire capture and allocate its sample buffers. */
PLAINROOT_AUDIO_API plainroot_audio_result
plainroot_audio_capture_start_v1(plainroot_audio_capture* capture,
                               char* error, uint32_t error_capacity);

/** Stop the capture stream while retaining the handle. */
PLAINROOT_AUDIO_API void
plainroot_audio_capture_stop_v1(plainroot_audio_capture* capture);

/** Release the capture, its stream resources, and its activity descriptor. */
PLAINROOT_AUDIO_API void
plainroot_audio_capture_destroy_v1(plainroot_audio_capture* capture);

/** Call before starting capture to opt in to a pollable Linux eventfd.
 * The descriptor remains owned by capture until destroy. Drain it before
 * reading the latest snapshot. Activity notifications coalesce and cover
 * non-silent snapshots, transitions to silence, and stream state changes.
 * Spectrum analysis sleeps during settled silence and resumes on audio. */
PLAINROOT_AUDIO_API int
plainroot_audio_capture_activity_fd_v1(plainroot_audio_capture* capture);

/** Copies the latest interleaved PCM chunk, mono waveform, and channel spectra
 * into caller buffers. Any destination may be NULL to skip that data. On
 * BUFFER_TOO_SMALL, snapshot contains the required capacities. Without
 * spectrum analysis, spectrum_bins and spectrum_channels are both zero.
 * Set snapshot->struct_size to sizeof(*snapshot) before calling.
 * @param[in] capture Started capture handle.
 * @param[out] pcm Interleaved PCM destination, or NULL.
 * @param[in] pcm_capacity Number of float elements available in pcm.
 * @param[out] waveform Mono waveform destination, or NULL.
 * @param[in] waveform_capacity Number of float elements available in waveform.
 * @param[out] spectrum Spectrum destination, or NULL.
 * @param[in] spectrum_capacity Number of double elements available in spectrum.
 * @param[in,out] snapshot Initialized metadata destination.
 * @retval PLAINROOT_AUDIO_RESULT_NOT_STARTED The capture has not been started.
 */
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
