fake_backend_lib = static_library(
    'switchbe-fake',
    'src/fake_backend.cpp',
    include_directories: include_directories('include'),
    dependencies: [switchcore_dep],
    pic: true,
)

fake_backend_dep = declare_dependency(
    link_with: fake_backend_lib,
    include_directories: include_directories('include'),
    dependencies: [switchcore_dep],
)
