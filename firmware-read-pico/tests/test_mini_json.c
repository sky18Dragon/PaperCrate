#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mini_json.h"

int main(void)
{
    const char *health_v2 =
        "{\"ok\":true,\"protocol_version\":2,\"profiles\":[\"reterminal-sticky-v1\",\"read-pico-v1\"],"
        "\"mode\":\"playing\",\"playing\":true,\"shelf\":\"crate\",\"album_index\":3,"
        "\"album_count\":12,\"frame_ver\":42}";

    int pv = 0, idx = -1, cnt = 0, fver = 0;
    bool playing = false;
    char mode[16] = {0};
    char shelf[16] = {0};

    assert(mini_json_get_int(health_v2, "protocol_version", &pv) && pv == 2);
    assert(mini_json_get_bool(health_v2, "playing", &playing) && playing);
    assert(mini_json_get_string(health_v2, "mode", mode, sizeof(mode)) && strcmp(mode, "playing") == 0);
    assert(mini_json_get_string(health_v2, "shelf", shelf, sizeof(shelf)) && strcmp(shelf, "crate") == 0);
    assert(mini_json_get_int(health_v2, "album_index", &idx) && idx == 3);
    assert(mini_json_get_int(health_v2, "album_count", &cnt) && cnt == 12);
    assert(mini_json_get_int(health_v2, "frame_ver", &fver) && fver == 42);

    assert(mini_json_array_contains_string(health_v2, "profiles", "read-pico-v1"));
    assert(mini_json_array_contains_string(health_v2, "profiles", "reterminal-sticky-v1"));
    assert(!mini_json_array_contains_string(health_v2, "profiles", "read-pico"));
    assert(!mini_json_array_contains_string("{\"ok\":true}", "profiles", "read-pico-v1"));

    char decoded[64] = {0};
    mini_url_decode("My+Home%20Wi-Fi%21", decoded, sizeof(decoded));
    assert(strcmp(decoded, "My Home Wi-Fi!") == 0);

    printf("PASS: test_mini_json\n");
    return 0;
}
