#pragma once

#if defined(_WIN32)
#    if defined(MCVR_CORE_EXPORTS)
#        define MCVR_CORE_API __declspec(dllexport)
#    else
#        define MCVR_CORE_API __declspec(dllimport)
#    endif
#else
#    define MCVR_CORE_API
#endif
