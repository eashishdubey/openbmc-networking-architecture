factory_deps = [switchcore_dep, fake_backend_dep, nlohmann_json_dep]
factory_args = []
if get_option('backend-switchdev').allowed()
    factory_deps += switchdev_backend_dep
    factory_args += '-DHAVE_SWITCHDEV'
endif
if get_option('backend-swss').allowed()
    factory_deps += swss_backend_dep
    factory_args += '-DHAVE_SWSS'
endif

backend_factory_lib = static_library(
    'switchd-backend-factory',
    'src/backend_factory.cpp',
    dependencies: factory_deps,
    cpp_args: factory_args,
)
backend_factory_dep = declare_dependency(
    link_with: backend_factory_lib,
    include_directories: include_directories('src'),
    dependencies: factory_deps,
)

# Host-runnable simulator: always built, used by tools/ and tests/.
switchd_sim = executable(
    'switchd-sim',
    'src/sim_main.cpp',
    dependencies: [switchcore_dep, fake_backend_dep],
    install: false,
)

if have_dbus
    switchd_exe = executable(
        'phosphor-switchd',
        'src/dbus_service.cpp',
        'src/logging_sink.cpp',
        'src/main.cpp',
        dependencies: [
            backend_factory_dep,
            sdbusplus_dep,
            phosphor_logging_dep,
            boost_dep,
        ],
        cpp_args: [
            '-DSWITCHD_DATA_DIR="' + get_option('data-dir') + '"',
            '-DSWITCHD_STATE_DIR="' + get_option('state-dir') + '"',
            '-DBOOST_ASIO_DISABLE_THREADS',
            '-DBOOST_ASIO_NO_DEPRECATED',
        ],
        install: true,
        install_dir: get_option('libexecdir') / 'phosphor-switchd',
    )

    systemd_dep = dependency('systemd')
    install_data(
        'service_files/xyz.openbmc_project.Network.Switch.service',
        'service_files/switch-ready.target',
        install_dir: systemd_dep.get_variable('systemdsystemunitdir'),
    )
    install_data(
        'service_files/xyz.openbmc_project.Network.Switch.conf',
        install_dir: get_option('datadir') / 'dbus-1' / 'system.d',
    )
endif
