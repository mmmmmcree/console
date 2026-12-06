#pragma once

#include <console/config/defaults.h>
#include <console/config/macros.h>
#include <console/core/Console.h>
#include <console/core/error.h>
#include <console/declarations/concepts.h>
#include <console/declarations/enums.h>
#include <console/declarations/structs.h>
#include <console/export.h>
#include <console/options.h>
#include <console/utils/AnyWakeableRef.h>
#include <console/utils/enum_flags.h>

LCF_CONSOLE_EXPORT
namespace lcf::console {

LCF_CONSOLE_API int version() noexcept;

} // namespace lcf::console
