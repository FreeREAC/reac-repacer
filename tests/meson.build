# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Pau Aliagas <linuxnow@gmail.com>
#
# The tests include tools/reac_repacer.c directly (its inject paths are static
# and driven off file-scope state), so they carry the daemon's own dependencies.

python3 = find_program('python3')

test_inject = executable('test-inject',
  'test_inject.c',
  dependencies : repacer_deps,
  install : false)
test('inject-goldens', test_inject)

test_geometry = executable('test-geometry',
  'test_geometry.c',
  dependencies : repacer_deps,
  install : false)
test('frame-geometry', test_geometry)

test_retarget = executable('test-retarget',
  'test_retarget.c',
  dependencies : repacer_deps,
  install : false)
test('hot-retarget', test_retarget)

test_etf_clock = executable('test-etf-clock',
  'test_etf_clock.c',
  dependencies : repacer_deps,
  install : false)
test('etf-clock-set', test_etf_clock)

# The whole program: a depth set live, and then a change of the sample rate.
live_depth = files('live_depth.py')
test('live-depth', python3,
  args : [live_depth, reac_repacer_exe],
  timeout : 90)

test_plc = executable('test-plc',
  'test_plc.c',
  dependencies : repacer_deps,
  install : false)
test('gap-concealment', test_plc)

test_conf = executable('test-conf',
  'test_conf.c',
  dependencies : repace_dep,
  install : false)
test('conf-readers', test_conf)

# The properties of fuzz/ hold in the ordinary run too: each harness over its corpus
# and 3000 inputs made from it (fuzz/made-inputs.c), with no clang and no sanitizer.
# gcc takes the harnesses' empty copy (no byte, no read) for an uninitialized one.
law_args = ['-D_DEFAULT_SOURCE'] + cc.get_supported_arguments('-Wno-maybe-uninitialized')
foreach h : ['wire', 'egress', 'lock', 'uci']
  test('law-' + h, executable('law-' + h,
      '../fuzz/fuzz_@0@.c'.format(h), '../fuzz/made-inputs.c',
      c_args : law_args,
      dependencies : [repace_dep, libreac_dep],
      install : false),
    args : [meson.project_source_root() / 'fuzz/corpus' / h, '3000'])
endforeach

# The router's launch-time queue goes with the setting that asked for it.
test('etf-queue-goes-with-its-setting', find_program('sh'),
  args : [files('etf_queue.sh'), meson.project_source_root() / 'openwrt/files/reac-repacer.init'])

# The README carries pitch + install; the build steps live in BUILDING.md.
readme_no_build = files('readme_no_build.py')
test('readme-no-build-command', python3,
  args : [readme_no_build, meson.project_source_root() / 'README.md'])
test('readme-no-build-self-test', python3,
  args : [readme_no_build, '--self-test'])

# One release, one version: meson, the spec and both OpenWrt recipes.
one_version = files('one_version.py')
test('one-version', python3,
  args : [one_version, meson.project_source_root()])
test('one-version-self-test', python3,
  args : [one_version, '--self-test'])

# One port form, one name per flag: the removed spellings are refused.
cli_refusals = files('cli_refusals.py')
test('cli-refusals', python3,
  args : [cli_refusals, reac_repacer_exe])
