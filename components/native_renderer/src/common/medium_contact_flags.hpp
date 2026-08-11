#ifndef MEDIUM_CONTACT_FLAGS_HPP
#define MEDIUM_CONTACT_FLAGS_HPP

#ifdef __cplusplus
#    include <cstdint>
namespace mcvr::medium {
#    define MEDIUM_FILTER_CONST inline constexpr uint32_t
#else
#    define MEDIUM_FILTER_CONST const uint
#endif

MEDIUM_FILTER_CONST MEDIUM_FILTER_UNCERTAIN = 1u;
MEDIUM_FILTER_CONST MEDIUM_FILTER_OPAQUE_HINT = 2u;

#undef MEDIUM_FILTER_CONST
#ifdef __cplusplus
} // namespace mcvr::medium
#endif
#endif
