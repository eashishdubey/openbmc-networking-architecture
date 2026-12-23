hiredis_dep = dependency('hiredis', required: get_option('hiredis'))
swss_args = hiredis_dep.found() ? ['-DHAVE_HIREDIS'] : []

swss_backend_lib = static_library(
    'switchbe-swss',
    'src/config_db.cpp',
    'src/hiredis_client.cpp',
    'src/swss_backend.cpp',
    include_directories: include_directories('include'),
    dependencies: [switchcore_dep, hiredis_dep],
    cpp_args: swss_args,
    pic: true,
)

swss_backend_dep = declare_dependency(
    link_with: swss_backend_lib,
    include_directories: include_directories('include'),
    dependencies: [switchcore_dep, hiredis_dep],
    compile_args: swss_args,
)
