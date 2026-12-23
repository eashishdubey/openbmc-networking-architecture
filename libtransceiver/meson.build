transceiver_inc = include_directories('include')

transceiver_lib = static_library(
    'transceiver',
    'src/i2c.cpp',
    'src/module.cpp',
    'src/scheduler.cpp',
    include_directories: transceiver_inc,
    pic: true,
)

transceiver_dep = declare_dependency(
    link_with: transceiver_lib,
    include_directories: transceiver_inc,
)
