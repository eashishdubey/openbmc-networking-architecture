if have_dbus
    executable(
        'phosphor-transceiverd',
        'src/main.cpp',
        dependencies: [
            transceiver_dep,
            nlohmann_json_dep,
            sdbusplus_dep,
            phosphor_logging_dep,
            boost_dep,
        ],
        cpp_args: [
            '-DTRANSCEIVERD_CONFIG="' + get_option('data-dir') + '/cages.json"',
            '-DBOOST_ASIO_DISABLE_THREADS',
            '-DBOOST_ASIO_NO_DEPRECATED',
        ],
        install: true,
        install_dir: get_option('libexecdir') / 'phosphor-transceiverd',
    )
    install_data(
        'service_files/xyz.openbmc_project.Network.Transceiver.service',
        install_dir: dependency('systemd').get_variable('systemdsystemunitdir'),
    )
endif
