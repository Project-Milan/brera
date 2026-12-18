// The areas this library logs under; a host sets their levels like any other porta area.
#pragma once
#include "porta/log.hpp"

namespace brera {

inline const porta::log::Area kLog{"ui"};         // screens, resolving, bindings
inline const porta::log::Area kAnimLog{"uianim"}; // .uianimation state poses and sequences

} // namespace brera
