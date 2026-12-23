// Build with -I<patched mkxp-z>/src on a host C++17 compiler.
#include "nx_view.h"
#include <cassert>

int main() {
    using namespace nxview;
    const auto fit = layout(1280, 720, 544, 416, false, true, false);
    assert(fit.x == 169 && fit.y == 0 && fit.w == 942 && fit.h == 720);
    const auto xp = layout(1280, 720, 640, 480, false, true, false);
    assert(xp.x == 160 && xp.w == 960 && xp.h == 720);
    const auto stretch = layout(1280, 720, 544, 416, false, false, false);
    assert(stretch.x == 0 && stretch.w == 1280 && stretch.h == 720);
    const auto native = layout(1280, 720, 544, 416, true, true, false);
    assert(native.x == 368 && native.y == 152 && native.w == 544 && native.h == 416);
    const auto small = layout(640, 360, 800, 600, true, true, false);
    assert(small.x == 80 && small.w == 480 && small.h == 360);
    const auto integer = layout(1920, 1080, 544, 416, false, true, true);
    assert(integer.w == 1088 && integer.h == 832);
    Axis x{1280,1280,fit.x,fit.w,544}, y{416,720,0,720,416};
    assert(!x.inside(168) && x.map(169) == 0 && x.map(1110) == 543 && !x.inside(1111));
    assert(x.map(640) == 272 && y.map(208) == 208);
    Axis nonuniform{544,1280,169,942,544};
    assert(nonuniform.map(272) == 272 && !nonuniform.inside(0));
}
