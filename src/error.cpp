#include <console/error.h>

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace lcf::console {

namespace {

constexpr std::array<std::string_view, 7> k_error_messages {{
    "success",
    "invalid argument",
    "standard streams are already attached",
    "standard streams are not attached",
    "failed to redirect standard I/O streams",
    "failed to write to redirected stdin",
    "console memory allocation failed",
}};

class ConsoleErrorCategory final : public std::error_category
{
public:
    const char * name() const noexcept override { return "lcf.console"; }

    std::string message(int value) const override
    {
        if (value >= 0 and static_cast<std::size_t>(value) < k_error_messages.size()) {
            return std::string {k_error_messages[static_cast<std::size_t>(value)]};
        }
        return "unknown console error";
    }
};

} // namespace

const std::error_category & console_category() noexcept
{
    static const ConsoleErrorCategory k_category {};
    return k_category;
}

} // namespace lcf::console
