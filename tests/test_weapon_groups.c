// Host tests for main/weapon_groups.h: counting, positions and wrap-around navigation.
#include <assert.h>
#include <string.h>

#include "weapon_groups.h"

// The functions take the table as a parameter, so these tests use their own small table.
int main(void) {
    wpn_def_t d[7];
    memset(d, 0, sizeof(d));
    const int groups[7] = { WPN_GROUP_ASSAULT, WPN_GROUP_ASSAULT, WPN_GROUP_BATTLE, WPN_GROUP_ASSAULT,
                            WPN_GROUP_PISTOL, WPN_GROUP_PISTOL, WPN_GROUP_ASSAULT };
    for (int i = 0; i < 7; i++) d[i].group = (uint8_t)groups[i];
    const size_t n = 7;

    assert(wpn_group_count(d, n, WPN_GROUP_ASSAULT) == 4);
    assert(wpn_group_count(d, n, WPN_GROUP_PISTOL) == 2);
    assert(wpn_group_count(d, n, WPN_GROUP_BATTLE) == 1);
    assert(wpn_group_count(d, n, WPN_GROUP_SMG) == 0);
    assert(wpn_group_first(d, n, WPN_GROUP_PISTOL) == 4);
    assert(wpn_group_first(d, n, WPN_GROUP_SMG) == n);

    assert(wpn_group_pos(d, n, 3) == 2);
    assert(wpn_group_pos(d, n, 6) == 3);
    assert(wpn_group_at(d, n, WPN_GROUP_ASSAULT, 3) == 6);
    assert(wpn_group_at(d, n, WPN_GROUP_ASSAULT, 4) == n);

    // Step stays inside the group and wraps.
    assert(wpn_group_step(d, n, 0, +1) == 1);
    assert(wpn_group_step(d, n, 1, +1) == 3);
    assert(wpn_group_step(d, n, 6, +1) == 0);
    assert(wpn_group_step(d, n, 0, -1) == 6);
    assert(wpn_group_step(d, n, 4, -1) == 5);
    assert(wpn_group_step(d, n, 2, +1) == 2);          // single weapon in the group

    // Category menu skips empty groups.
    assert(wpn_group_step_nonempty(d, n, WPN_GROUP_BATTLE, +1) == WPN_GROUP_PISTOL);  // SMG empty
    assert(wpn_group_step_nonempty(d, n, WPN_GROUP_PISTOL, -1) == WPN_GROUP_BATTLE);

    assert(strcmp(wpn_group_name(WPN_GROUP_BATTLE), "战斗步枪") == 0);
    assert(strcmp(wpn_group_name(WPN_GROUP_SHOTGUN), "霰弹枪") == 0);
    assert(strcmp(wpn_group_name_en(WPN_GROUP_ASSAULT, true), "Assault Rifles") == 0);
    assert(strcmp(wpn_group_name_en(WPN_GROUP_ASSAULT, false), "Assault") == 0);
    assert(strcmp(wpn_group_name_en(9, true), "?") == 0);
    assert(wpn_group_step_nonempty(d, n, WPN_GROUP_SHOTGUN, +1) == WPN_GROUP_PISTOL);   // wraps from the last group
    assert(strcmp(wpn_group_name(9), "?") == 0);
    return 0;
}
