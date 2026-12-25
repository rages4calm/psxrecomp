#pragma once
/* [video] base_aspect: the shape the original 4:3 picture is shown in, W:H
 * from 1:2 to 4:1. */
#include <retro_presentation/aspect.hpp>

static inline int valid_base_aspect(const char* text) {
    retro::presentation::Aspect a{};
    return retro::presentation::parse_aspect(text, a) && 2 * a.num >= a.den && a.num <= 4 * a.den;
}
