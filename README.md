# plainroot-audio

`plainroot-audio` captures normalized audio from PipeWire, keeps a bounded latest
waveform and spectrum snapshot, and computes spectrum data through Cava's
public analyzer API. It is intended for applications that want audio input
without embedding PipeWire or Cava implementation details.

## Source selection

The initial API supports the default output monitor, a named PipeWire input
node, or a named output monitor node. For named sources, pass the PipeWire node
name in `source_node_name`; the capture stream reconnects when PipeWire drops
it.

`plainroot_audio_source_list_discover_v1` provides a one-shot PipeWire node
snapshot for source pickers. It returns explicit input nodes and output
monitors with a stable `node.name` identity and the node's user-facing
description. The system default output monitor remains a built-in source kind
and is not included in the enumerated node list. The list is only a snapshot;
the chosen node may disappear before a capture starts, and applications
should retain the saved identity while presenting it as unavailable.

## Snapshot contract

The API is a versioned C interface with opaque capture handles. Consumers pass
their own PCM, waveform, and spectrum buffers to
`plainroot_audio_capture_read_v1`; each may be omitted by passing `NULL`. The PCM
buffer contains the most recent interleaved chunk of up to 4096 normalized
float frames. Its required element capacity is
`pcm_frames * pcm_channels`, with sample rate and channel count in the snapshot.
The waveform contains up to 512 mono float samples normalized to `[-1, 1]`.
Spectrum data contains `spectrum_bins * spectrum_channels` doubles in
channel-major order, with up to 2048 bins per channel. As of 0.1.2,
`spectrum_bins = 0` in the capture options skips Cava analysis and returns
zero spectrum bins and channels. PCM, waveform, and activity notifications
work in either capture mode. A snapshot includes a
sequence number, PipeWire timestamp, streaming state, silence flag, and
underrun flag. Set `snapshot.struct_size` before reading; the function reports
`PLAINROOT_AUDIO_RESULT_BUFFER_TOO_SMALL` and required sizes when supplied arrays
are undersized. Reading never exposes internal PipeWire buffers.

Configuration is copied during create, so the caller may release its options
and source-name storage after `plainroot_audio_capture_create_v1` returns.
Create and start report errors through caller-owned character buffers. The
real-time PipeWire callback uses bounded processing chunks and never waits for
snapshot readers.

Polling consumers can opt in to `plainroot_audio_capture_activity_fd_v1`
before starting capture. The capture owns this nonblocking eventfd. Drain it
and read the latest snapshot when it becomes readable. It coalesces active
audio, transitions to silence, and stream state changes. A running capture
retries its connection if the PipeWire server restarts. With activity
notifications enabled, spectrum analysis sleeps after 250 ms of silence
and resumes with the next active buffer.

## Build dependencies

- PipeWire development files, version 1.0.5 or newer
- Cava 0.10.6 or newer. Meson checks for `cava.pc` first and falls back to
  `libcava.pc` if the first package is absent or below the minimum version.
- Meson 1.3 or newer and a C++23 compiler

The library is LGPL-3.0-or-later and installs its public header and pkg-config
metadata through Meson.
