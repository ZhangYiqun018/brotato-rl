#include "../oracle/weapon_fields.h"

int main() {
    const float durations[] = {0.01f, 0.02f, 0.05f, 0.1f, 0.142f, 0.15f, 0.2f};
    int i = 0;
    for (float d : durations)
        printf("{\"index\":%d,\"recoil_duration\":%g,\"freeze_frames\":%d}\n",
               i++, d, (int)bt_ranged_recoil_freeze_frames(d));
}
