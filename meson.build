project(
  'plainroot-state', ['c', 'cpp'],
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

threads_dep = dependency('threads')
public_inc = include_directories('include')

state_library = library(
  'plainroot-state',
  'src/store.cpp',
  'src/transaction.cpp',
  'src/value.cpp',
  'src/notifications.cpp',
  'src/update.cpp',
  'src/form.cpp',
  include_directories: public_inc,
  dependencies: [threads_dep],
  cpp_args: ['-DPLAINROOT_STATE_BUILD', '-fvisibility-inlines-hidden'],
  gnu_symbol_visibility: 'hidden',
  version: meson.project_version(),
  soversion: '0',
  link_args: ['-Wl,--version-script=' +
    (meson.current_source_dir() / 'plainroot-state.map')],
  link_depends: files('plainroot-state.map'),
  install: true,
)

install_headers(
  'include/plainroot/state/export.h',
  'include/plainroot/state/state.h',
  'include/plainroot/state/state.hpp',
  'include/plainroot/state/form.h',
  'include/plainroot/state/form.hpp',
  subdir: 'plainroot/state',
)

pkg = import('pkgconfig')
pkg.generate(
  state_library,
  name: 'plainroot-state',
  description: 'Typed revisioned in-process application state for PlainrootDE',
  version: meson.project_version(),
  subdirs: '.',
)

executable(
  'plainroot-state-cli',
  'examples/state_cli.cpp',
  include_directories: public_inc,
  link_with: state_library,
  install: false,
)

state_api_test = executable(
  'plainroot-state-api-test',
  'tests/state_api_test.cpp',
  include_directories: public_inc,
  link_with: state_library,
  install: false,
  build_by_default: get_option('build_tests'),
)
test('state-api', state_api_test)

state_revision_exhaustion_test = executable(
  'plainroot-state-revision-exhaustion-test',
  'tests/revision_exhaustion_test.cpp',
  include_directories: [public_inc, include_directories('src')],
  link_with: state_library,
  install: false,
  build_by_default: get_option('build_tests'),
)
test('state-revision-exhaustion', state_revision_exhaustion_test)

state_stage2_test = executable(
  'plainroot-state-stage2-test',
  'tests/stage2_test.cpp',
  include_directories: public_inc,
  dependencies: [threads_dep],
  link_with: state_library,
  install: false,
  build_by_default: get_option('build_tests'),
)
test('state-stage2', state_stage2_test)

state_c_api_test = executable(
  'plainroot-state-c-api-test',
  'tests/c_api_test.c',
  include_directories: public_inc,
  link_with: state_library,
  install: false,
  build_by_default: get_option('build_tests'),
)
test('state-c-api', state_c_api_test)

state_concurrency_test = executable(
  'plainroot-state-concurrency-test',
  'tests/concurrency_test.cpp',
  include_directories: public_inc,
  dependencies: [threads_dep],
  link_with: state_library,
  install: false,
  build_by_default: get_option('build_tests'),
)
test('state-concurrency', state_concurrency_test, timeout: 30)

state_form_test = executable(
  'plainroot-state-form-test',
  'tests/form_test.cpp',
  include_directories: public_inc,
  link_with: state_library,
  install: false,
  build_by_default: get_option('build_tests'),
)
test('state-form', state_form_test)
