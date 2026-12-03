#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mini_json.h"

int main(void)
{
    const char *health =
        "{\"ok\":true,\"mode\":\"album_player\",\"auth\":true,"
        "\"crate_count\":12,\"recent_count\":4,"
        "\"state\":{\"type\":\"state\",\"mode\":\"album_player\","
        "\"playing\":false,\"shelf\":\"recent\",\"album_index\":3,"
        "\"album_count\":4,\"album_name\":\"Jay \\\"2000\\\"\",\"frame_ver\":42}}";

    bool ok = false, playing = true;
    int idx = -1, count = -1, ver = -1, missing = 99;
    char mode[32] = {0}, shelf[16] = {0}, album[32] = {0};

    assert(mini_json_get_bool(health, "ok", &ok) && ok == true);
    assert(mini_json_get_bool(health, "playing", &playing) && playing == false);
    assert(mini_json_get_int(health, "album_index", &idx) && idx == 3);
    assert(mini_json_get_int(health, "album_count", &count) && count == 4);
    assert(mini_json_get_int(health, "frame_ver", &ver) && ver == 42);
    assert(!mini_json_get_int(health, "nonexistent", &missing) && missing == 99);
    assert(mini_json_get_string(health, "mode", mode, sizeof(mode)) && strcmp(mode, "album_player") == 0);
    assert(mini_json_get_string(health, "shelf", shelf, sizeof(shelf)) && strcmp(shelf, "recent") == 0);
    assert(mini_json_get_string(health, "album_name", album, sizeof(album)) && strcmp(album, "Jay \"2000\"") == 0);

    char decoded[64] = {0};
    mini_url_decode("My+WiFi%21%40%23_Pass%25", decoded, sizeof(decoded));
    assert(strcmp(decoded, "My WiFi!@#_Pass%") == 0);

    printf("All mini_json tests PASSED.\n");
    return 0;
}
