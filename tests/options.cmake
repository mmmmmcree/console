include_guard(DIRECTORY)

# Automated test suites; loaded only when BUILD_TESTS is enabled.
option(${lib_option_prefix}_BUILD_VERIFY "Register ${lib_name} GoogleTest verification target" ON)
