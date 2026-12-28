// SPDX-License-Identifier: GPL-2.0-only
// The client of server/cross-save against a real server: cross_save_fixture COMMAND [ARGUMENT...]. Each run is one device, whose
// files are beside $PS4_CONFIG_PATH.
#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ps4_config.h"
#include "ps4_cross_save.h"

static Ps4Config g_config;
Ps4Config *ps4_config_get(void) { return &g_config; }
void ps4_config_lock(void) {}
void ps4_config_unlock(void) {}

static Ps4CrossSaveView wait_for(void) {
    Ps4CrossSaveView view;
    for (int i = 0; ps4_cross_save_view(&view), view.busy; i++) assert(i < 3000), usleep(10000);
    return view;
}

static void check_reading(void) {
    char code[PS4_CROSS_SAVE_CODE + 1], url[64];
    assert(!ps4_cross_save_read_code(" abcd-efgh jkmn-pqrs ", code) && !strcmp(code, "ABCDEFGHJKMNPQRS"));
    assert(!ps4_cross_save_read_code("oOiIlL00-00000000", code) && !strcmp(code, "0011110000000000"));
    assert(ps4_cross_save_read_code("ABCD-EFGH-JKMN-PQR", code) && ps4_cross_save_read_code("ABCD-EFGH-JKMN-PQRST", code));
    assert(ps4_cross_save_read_code("ABCD-EFGH-JKMN-PQRU", code)); // no U
    static const char *const kAddresses[][2] = {
        {" saves.example.com/ ", "https://saves.example.com"}, {"https://a.b:8443/x/", "https://a.b:8443/x"},
        {"192.168.1.20:8787", "http://192.168.1.20:8787"}, {"tower.local:8787", "http://tower.local:8787"},
        {"http://localhost:1", "http://localhost:1"}, {"100.64.0.1", "http://100.64.0.1"}, {"8.8.8.8", "https://8.8.8.8"},
        {"http://saves.example.com", NULL}, {"http://192.168.1.20.example.com", NULL}, {"https://", NULL}, {"", NULL},
        {"a@b.c", NULL}, {"a.b?x=1", NULL}, {"ftp://a.b", "https://ftp://a.b"}};
    for (size_t i = 0; i < sizeof kAddresses / sizeof kAddresses[0]; i++) {
        const int rc = ps4_cross_save_read_server(kAddresses[i][0], url, sizeof url);
        if (rc ? kAddresses[i][1] != NULL : !kAddresses[i][1] || strcmp(url, kAddresses[i][1])) {
            fprintf(stderr, "'%s' -> %s\n", kAddresses[i][0], rc ? "refused" : url);
            abort();
        }
    }
    assert(ps4_cross_save_read_server("saves.example.com", url, 10));
}

int main(int argc, char **argv) {
    snprintf(g_config.path, sizeof g_config.path, "%s", getenv("PS4_CONFIG_PATH"));
    const char *command = argc > 1 ? argv[1] : "", *game = argc > 2 ? argv[2] : "";
    Ps4CrossSaveView view;
    if (!strcmp(command, "reading")) {
        check_reading();
        return 0;
    }
    if (!strcmp(command, "server")) ps4_cross_save_set_server(game);
    else if (!strcmp(command, "create")) ps4_cross_save_create();
    else if (!strcmp(command, "enter")) ps4_cross_save_enter(game);
    else if (!strcmp(command, "unlink")) ps4_cross_save_unlink();
    else if (!strcmp(command, "blind")) return !ps4_cross_save_send("CUSA12636", "x", 1); // nothing was fetched
    else if (!strcmp(command, "load") || !strcmp(command, "save")) { // GAME [TEXT [seconds between]]
        if (ps4_cross_save_fetch(game)) return puts("cannot start"), 0;
        assert(ps4_cross_save_fetch(game)); // one at a time
        view = wait_for();
        const Ps4CrossSaveState state = ps4_cross_save_state();
        if (command[0] == 's' && state != PS4_CROSS_SAVE_FAILED) {
            if (argc > 4) sleep((unsigned)atoi(argv[4]));
            assert(!ps4_cross_save_send(game, argv[3], strlen(argv[3])));
        } else if (state == PS4_CROSS_SAVE_DONE) {
            size_t size, again;
            uint8_t *save = ps4_cross_save_take(&size);
            assert(save && !ps4_cross_save_take(&again));
            printf("%.*s\n", (int)size, save);
            free(save);
        }
    } else if (strcmp(command, "view")) return 2;
    view = wait_for();
    printf("%s|%s|%s|%d\n", view.server, view.code, view.note, view.error);
    return 0;
}
