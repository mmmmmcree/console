set(cli_target ${lib_example_target_prefix}_cli)
add_executable(${cli_target} ${lib_example_exclude_from_all} cli_main.cpp)
lcf_executable_target(${cli_target})
