#include "nxrpg_touch.h"
#include <cassert>

int main() {
    int x = -1, y = -1;
    assert(nxrpg_touch::Map(160, 0, false, 320, 240, x, y) && x == 0 && y == 0);
    assert(nxrpg_touch::Map(1119, 719, false, 320, 240, x, y) && x == 319 && y == 239);
    assert(!nxrpg_touch::Map(159, 0, false, 320, 240, x, y));
    assert(!nxrpg_touch::Map(1120, 0, false, 320, 240, x, y));
    assert(nxrpg_touch::Map(0, 0, true, 320, 240, x, y) && x == 0 && y == 0);
    assert(nxrpg_touch::Map(1279, 719, true, 320, 240, x, y) && x == 319 && y == 239);
    assert(!nxrpg_touch::Map(1280, 0, true, 320, 240, x, y));
    assert(!nxrpg_touch::Map(0, 720, true, 320, 240, x, y));
    assert(!nxrpg_touch::Map(0, 0, true, 0, 240, x, y));
}
