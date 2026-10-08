project(
  'lattice-audio',
  ['c', 'cpp'],
  version: '0.1.0',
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

pipewire_dep = dependency('libpipewire-0.3', version: '>= 0.3')
cava_dep = dependency('cava', version: '>= 0.10.6')

audio_library = library(
  'lattice-audio',
  [
    'src/audio.cpp',
    'src/cava_analyzer.cpp',
    'src/pipewire_capture.cpp',
  ],
  dependencies: [pipewire_dep, cava_dep],
  include_directories: include_directories('include'),
  cpp_args: ['-DLATTICE_AUDIO_BUILD', '-fvisibility-inlines-hidden'],
  version: meson.project_version(),
  soversion: '0',
  gnu_symbol_visibility: 'hidden',
  link_args: ['-Wl,--version-script=' +
    (meson.current_source_dir() / 'lattice-audio.map')],
  link_depends: files('lattice-audio.map'),
  install: true,
)

install_headers('include/lattice/audio/audio.h', subdir: 'lattice/audio')

pkg = import('pkgconfig')
pkg.generate(
  audio_library,
  name: 'lattice-audio',
  description: 'PipeWire capture and Cava analysis for LatticeDesktop',
  version: meson.project_version(),
  subdirs: '.',
)
