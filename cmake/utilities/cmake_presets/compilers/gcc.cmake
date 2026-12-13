lcf_cmake_preset_compiler(gcc
    DISPLAY_NAME "GCC"
    DESCRIPTION "GNU Compiler Collection (g++)"
    GENERATOR "Ninja Multi-Config"
    C_COMPILER gcc
    CXX_COMPILER g++
    CONFIGURATIONS Debug Release RelWithDebInfo MinSizeRel
)
