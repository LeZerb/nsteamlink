#include "services/last_host.h"
#include "ui/ui_model.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void write_file(const char *dir, const char *text) {
    char path[512];
    snprintf(path, sizeof(path), "%s/last_host.conf", dir);
    FILE *f = fopen(path, "wb");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}
static void storage(void) {
    char dir[] = "/tmp/nsl-last-host-XXXXXX";
    assert(mkdtemp(dir));
    assert(sl_last_host_load(dir) == 0); /* no file: no hint */
    assert(!sl_last_host_save(dir, 0));
    assert(sl_last_host_save(dir, UINT64_C(0x90071992547409f1)));
    assert(sl_last_host_load(dir) == UINT64_C(0x90071992547409f1));
    assert(sl_last_host_save(dir, 42)); /* replaces */
    assert(sl_last_host_load(dir) == 42);
    write_file(dir, "version=2\nclient_id=000000000000002a\n");
    assert(sl_last_host_load(dir) == 0);
    write_file(dir, "version=1\nclient_id=2a\n");
    assert(sl_last_host_load(dir) == 0);
    write_file(dir, "version=1\nclient_id=000000000000002a\nextra");
    assert(sl_last_host_load(dir) == 0);
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", dir);
    assert(system(cmd) == 0);
}
static void selection(void) {
    sl_auth_store store;
    memset(&store, 0, sizeof(store));
    sl_host_registry_init(&store.registry);
    const char *names[] = {"Desk", "Living room", "Office"};
    for (int i = 0; i < 3; ++i) {
        sl_host *h = &store.registry.hosts[store.registry.count++];
        *h = (sl_host){.id = (uint64_t)i + 1, .client_id = 100 + (uint64_t)i, .paired = true};
        snprintf(h->name, sizeof(h->name), "%s", names[i]);
        snprintf(h->address, sizeof(h->address), "10.0.0.%d", i + 1);
    }
    store.registry.selected = 0; /* as sl_auth_load leaves it */
    static sl_ui_model m;
    sl_ui_init(&m, &store);
    /* Saved host offline (never observed in this run): still selected. */
    sl_ui_select_last_host(&m, 102);
    assert(m.store.registry.selected == 2 && !sl_host_online(&m.store.registry.hosts[2], m.now));
    /* Discovery of other hosts keeps the selection. */
    sl_host seen = {.client_id = 100};
    snprintf(seen.name, sizeof(seen.name), "Desk");
    assert(sl_host_observe(&m.store.registry, &seen, 1000));
    seen.client_id = 555;
    assert(sl_host_observe(&m.store.registry, &seen, 1000));
    assert(m.store.registry.selected == 2);
    /* Unknown (removed) or no saved host: default selection. */
    sl_ui_init(&m, &store);
    sl_ui_select_last_host(&m, 999);
    assert(m.store.registry.selected == 0);
    sl_ui_select_last_host(&m, 0);
    assert(m.store.registry.selected == 0);
}
int main(void) {
    storage();
    selection();
    puts("last host tests passed");
    return 0;
}
