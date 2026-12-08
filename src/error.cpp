#include <console/error.h>

#include <string>

namespace lcf::console {

namespace {

const std::error_category & get_console_error_category() noexcept;

} // namespace

const std::error_category & console_category() noexcept
{
    return get_console_error_category();
}

namespace {

class ConsoleErrorCategory final : public std::error_category
{
public:
    const char * name() const noexcept override { return "lcf.console"; }

    std::string message(int value) const override
    {
        switch (static_cast<errc>(value)) {
            case errc::ok: { return "success"; }
            case errc::invalid_argument: { return "invalid argument"; }
            case errc::already_attached: { return "standard streams are already attached"; }
            case errc::not_attached: { return "standard streams are not attached"; }
            case errc::io_redirect_failed: { return "failed to redirect standard I/O streams"; }
            case errc::io_write_failed: { return "failed to write to redirected stdin"; }
            case errc::allocation_failed: { return "console memory allocation failed"; }
        }
        return "unknown console error";
    }
};

const std::error_category & get_console_error_category() noexcept
{
    static const ConsoleErrorCategory k_category {};
    return k_category;
}

} // namespace

} // namespace lcf::console
