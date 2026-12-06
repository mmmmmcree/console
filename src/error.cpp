#include <console/core/error.h>

#include <array>
#include <string>
#include <string_view>

namespace lcf::console {

namespace {

class ConsoleErrorCategory final : public std::error_category
{
public:
    const char * name() const noexcept override { return "lcf.console"; }
    std::string message(int value) const override
    {
        constexpr std::array<std::string_view, 7> k_messages {
            "success",
            "invalid argument",
            "standard streams are already attached",
            "standard streams are not attached",
            "failed to redirect standard I/O streams",
            "failed to write to redirected stdin",
            "console memory allocation failed",
        };
        const auto idx = static_cast<std::size_t>(value);
        return std::string {idx < k_messages.size() ? k_messages[idx] : "unknown console error"};
    }
};

} // namespace

const std::error_category & console_category() noexcept
{
    static const ConsoleErrorCategory k_category {};
    return k_category;
}

} // namespace lcf::console
