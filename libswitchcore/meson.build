switchcore_inc = include_directories('include')

switchcore_lib = static_library(
    'switchcore',
    'src/commit.cpp',
    'src/json.cpp',
    'src/observability.cpp',
    'src/planner.cpp',
    'src/reconcile.cpp',
    'src/store.cpp',
    'src/types.cpp',
    'src/validator.cpp',
    include_directories: switchcore_inc,
    dependencies: [nlohmann_json_dep, openssl_dep],
    pic: true,
)

switchcore_dep = declare_dependency(
    link_with: switchcore_lib,
    include_directories: switchcore_inc,
    dependencies: [nlohmann_json_dep, openssl_dep],
)
