#pragma once

#if defined(LCF_CONSOLE_BUILDING_MODULE)
    #define LCF_CONSOLE_EXPORT export
#else
    #define LCF_CONSOLE_EXPORT
#endif
