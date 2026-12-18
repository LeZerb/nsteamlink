#pragma once
#include <stdbool.h>
#include <stdint.h>
/* The host (Steam clientId) of the last stream that started, so the home page
 * can select it on the next start even while it is offline. Only a selection
 * hint: never creates a host or grants authorization. 0: none/unreadable. */
uint64_t sl_last_host_load(const char *directory);
bool sl_last_host_save(const char *directory, uint64_t client_id);
