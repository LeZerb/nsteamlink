#include "last_host.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool paths(const char *dir, char *path, char *tmp, char *backup) {
    return snprintf(path, 512, "%s/last_host.conf", dir) < 512 &&
           snprintf(tmp, 512, "%s/last_host.tmp", dir) < 512 &&
           snprintf(backup, 512, "%s/last_host.bak", dir) < 512;
}
uint64_t sl_last_host_load(const char *dir) {
    char path[512], tmp[512], backup[512], text[64] = {0};
    if (!paths(dir, path, tmp, backup))
        return 0;
    FILE *file = fopen(path, "rb");
    if (!file && errno == ENOENT)
        file = fopen(backup, "rb");
    if (!file)
        return 0;
    size_t size = fread(text, 1, sizeof(text) - 1, file);
    bool ok = !ferror(file) && fgetc(file) == EOF;
    fclose(file);
    uint64_t id = 0;
    int used = 0;
    /* Exact schema only: anything else is no hint. */
    if (!ok || sscanf(text, "version=1\nclient_id=%16" SCNx64 "\n%n", &id, &used) != 1 ||
        (size_t)used != size || size != strlen("version=1\nclient_id=\n") + 16)
        return 0;
    return id;
}
bool sl_last_host_save(const char *dir, uint64_t client_id) {
    char path[512], tmp[512], backup[512];
    if (!client_id || !paths(dir, path, tmp, backup) || (mkdir(dir, 0700) && errno != EEXIST))
        return false;
    FILE *file = fopen(tmp, "wb");
    if (!file)
        return false;
    bool ok = fprintf(file, "version=1\nclient_id=%016" PRIx64 "\n", client_id) > 0;
    if (fflush(file))
        ok = false;
    if (ok && fsync(fileno(file)) && errno != ENOSYS && errno != EINVAL)
        ok = false;
    if (fclose(file))
        ok = false;
    if (ok && rename(tmp, path)) {
        ok = false;
        if (errno == EEXIST || errno == ENOTEMPTY) { /* rename that does not replace */
            if ((remove(backup) == 0 || errno == ENOENT) && rename(path, backup) == 0) {
                ok = rename(tmp, path) == 0;
                if (!ok)
                    rename(backup, path);
            }
        }
    }
    if (ok)
        remove(backup);
    else
        remove(tmp);
    return ok;
}
