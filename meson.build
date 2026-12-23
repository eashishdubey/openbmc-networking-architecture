project(
    'bmc-switch-authority',
    'cpp',
    version: '0.1.0',
    license: 'Apache-2.0',
    meson_version: '>=1.1.0',
    default_options: [
        'cpp_std=c++23',
        'warning_level=3',
        'werror=true',
        'buildtype=debugoptimized',
        'b_ndebug=if-release',
    ],
)

# Dependency rules (enforced by tools/check_layering.py in CI):
#   libswitchcore      -> std, nlohmann_json, openssl          (no D-Bus, no vendor)
#   backends/*         -> libswitchcore + their own SDK         (no D-Bus)
#   libtransceiver     -> std                                   (no D-Bus)
#   phosphor-switchd   -> everything above + sdbusplus/phosphor-logging
#   phosphor-transceiverd -> libtransceiver + sdbusplus

# Designated initializers that omit defaulted members are idiomatic here
# (CommitRequest{.user = ...}); GCC 13 warns on them under -Wextra.
add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

nlohmann_json_dep = dependency('nlohmann_json', version: '>=3.11')
openssl_dep = dependency('openssl', version: '>=3.0')
sdbusplus_dep = dependency('sdbusplus', required: get_option('dbus'))
phosphor_logging_dep = dependency(
    'phosphor-logging',
    required: get_option('dbus'),
)
boost_dep = dependency('boost', required: get_option('dbus'))
have_dbus = (sdbusplus_dep.found()
and phosphor_logging_dep.found()
and boost_dep.found()
)

subdir('libswitchcore')
subdir('backends/fake')
if get_option('backend-switchdev').allowed()
    subdir('backends/switchdev')
endif
if get_option('backend-swss').allowed()
    subdir('backends/swss')
endif
if get_option('backend-sai').enabled()
    subdir('backends/sai')
endif
subdir('libtransceiver')
subdir('phosphor-switchd')
subdir('phosphor-transceiverd')

if get_option('tests').allowed()
    subdir('test')
endif

summary(
    {
        'D-Bus daemons': have_dbus,
        'switchdev backend': get_option('backend-switchdev').allowed(),
        'SWSS backend': get_option('backend-swss').allowed(),
        'SAI backend': get_option('backend-sai').enabled(),
    },
    section: 'Components',
)
