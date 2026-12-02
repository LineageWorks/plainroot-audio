project(
  'plainroot-audio',
  ['c', 'cpp'],
  version: '0.1.2',
  license: 'LGPL-3.0-or-later',
  license_files: ['LICENSE', 'COPYING'],
  meson_version: '>= 1.3.0',
  default_options: [
    'warning_level=3',
    'c_std=c11',
    'cpp_std=c++23',
    'default_library=shared',
  ],
)

pipewire_dep = dependency('libpipewire-0.3', version: '>= 1.0.5')
cava_version = '>= 0.10.6'
cava_dep = dependency('cava', version: cava_version, method: 'pkg-config', required: false)
if not cava_dep.found()
  cava_dep = dependency('libcava', version: cava_version, method: 'pkg-config')
endif

audio_library = library(
  'plainroot-audio',
  [
    'src/audio.cpp',
    'src/cava_analyzer.cpp',
    'src/pipewire_capture.cpp',
    'src/pipewire_runtime.cpp',
    'src/source_discovery.cpp',
  ],
  dependencies: [pipewire_dep, cava_dep],
  include_directories: include_directories('include'),
  cpp_args: ['-DPLAINROOT_AUDIO_BUILD', '-fvisibility-inlines-hidden'],
  version: meson.project_version(),
  soversion: '0',
  gnu_symbol_visibility: 'hidden',
  link_args: ['-Wl,--version-script=' +
    (meson.current_source_dir() / 'plainroot-audio.map')],
  link_depends: files('plainroot-audio.map'),
  install: true,
)

install_headers('include/plainroot/audio/audio.h', subdir: 'plainroot/audio')

pkg = import('pkgconfig')
pkg.generate(
  audio_library,
  name: 'plainroot-audio',
  description: 'PipeWire capture and Cava analysis for PlainrootDE',
  version: meson.project_version(),
  subdirs: '.',
)
