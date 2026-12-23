switchdev_backend_lib = static_library(
    'switchbe-switchdev',
    'src/netlink.cpp',
    'src/switchdev_backend.cpp',
    include_directories: include_directories('include'),
    dependencies: [switchcore_dep],
    pic: true,
)

switchdev_backend_dep = declare_dependency(
    link_with: switchdev_backend_lib,
    include_directories: include_directories('include'),
    dependencies: [switchcore_dep],
)
