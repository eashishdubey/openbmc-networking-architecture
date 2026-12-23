gtest_dep = dependency('gtest', main: true, required: get_option('tests'))
gmock_dep = dependency('gmock', required: false)

if not gtest_dep.found()
    subdir_done()
endif

test_args = ['-DSOURCE_ROOT="' + meson.project_source_root() + '"']

unit_tests = {
    'types': [switchcore_dep],
    'json': [switchcore_dep],
    'validator': [fake_backend_dep],
    'planner': [fake_backend_dep],
    'commit': [fake_backend_dep],
    'store': [switchcore_dep],
    'reconcile': [fake_backend_dep],
    'observability': [switchcore_dep],
    'transceiver': [transceiver_dep],
}
if get_option('backend-swss').allowed()
    unit_tests += {'swss': [swss_backend_dep]}
endif

foreach name, deps : unit_tests
    exe = executable(
        'test_' + name,
        'unit/test_' + name + '.cpp',
        dependencies: deps + [gtest_dep],
        cpp_args: test_args,
    )
    test(name, exe, suite: 'unit', protocol: 'gtest')
endforeach

conformance_deps = [fake_backend_dep, gtest_dep]
conformance_args = test_args
if get_option('backend-swss').allowed()
    conformance_deps += swss_backend_dep
endif
if get_option('backend-switchdev').allowed()
    conformance_deps += switchdev_backend_dep
    conformance_args += '-DHAVE_SWITCHDEV'
endif
test(
    'backend-conformance',
    executable(
        'backend_conformance',
        'conformance/backend_conformance.cpp',
        dependencies: conformance_deps,
        cpp_args: conformance_args,
    ),
    suite: 'conformance',
    protocol: 'gtest',
)

python3 = find_program('python3')
test(
    'registry-consistency',
    python3,
    args: [files('../tools/check_registry.py'), meson.project_source_root()],
    suite: 'lint',
)
test(
    'layering',
    python3,
    args: [files('../tools/check_layering.py'), meson.project_source_root()],
    suite: 'lint',
)

# End-to-end D-Bus test: needs the daemon plus dbus-daemon and busctl.
dbus_daemon = find_program('dbus-daemon', required: false)
busctl = find_program('busctl', required: false)
if have_dbus and dbus_daemon.found() and busctl.found()
    test(
        'dbus-smoke',
        python3,
        args: [
            files('integration/dbus_smoke.py'),
            switchd_exe,
            meson.project_source_root(),
        ],
        suite: 'integration',
        timeout: 60,
    )
endif

sdbuspp = find_program('sdbus++', required: false)
if sdbuspp.found()
    test(
        'yaml-sdbus++',
        find_program('bash'),
        args: [files('../tools/check_yaml.sh'), meson.project_source_root()],
        suite: 'lint',
    )
endif
if run_command(python3, '-c', 'import jsonschema', check: false).returncode() == 0
    test(
        'schemas-vs-parser',
        python3,
        args: [
            files('../tools/swcfg.py'),
            'check-examples',
            meson.project_source_root(),
            '--sim',
            switchd_sim,
        ],
        suite: 'lint',
    )
endif
