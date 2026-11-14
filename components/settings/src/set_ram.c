#include "set.h"
#include <string.h>

static int find(const char *key)
{
    set_id_t id = set_id_from_key(key);
    return id == SET_COUNT ? -1 : (int)id;
}

static nd_err_t ram_read(void *ctx, const char *key, void *buf, size_t cap, size_t *len)
{
    set_ram_t *r = ctx;
    int i = find(key);
    if (i < 0) {
        return ND_ERR_ARG;
    }
    if (!r->e[i].used) {
        return ND_ERR_NOT_FOUND;
    }
    if (cap < r->e[i].len) {
        return ND_ERR_FULL;
    }
    memcpy(buf, r->e[i].data, r->e[i].len);
    *len = r->e[i].len;
    return ND_OK;
}

static nd_err_t ram_write(void *ctx, const char *key, const void *data, size_t len)
{
    set_ram_t *r = ctx;
    int i = find(key);
    if (i < 0 || len > sizeof r->e[i].data) {
        return ND_ERR_ARG;
    }
    r->writes++;
    if (r->fail) {
        return ND_ERR_IO;
    }
    memcpy(r->e[i].data, data, len);
    r->e[i].len = (uint8_t)len;
    r->e[i].used = true;
    return ND_OK;
}

static nd_err_t ram_commit(void *ctx)
{
    set_ram_t *r = ctx;
    r->commits++;
    return r->fail ? ND_ERR_IO : ND_OK;
}

void set_ram_backend_init(set_ram_t *ram, set_backend_t *be)
{
    memset(ram, 0, sizeof *ram);
    be->ctx = ram;
    be->read = ram_read;
    be->write = ram_write;
    be->commit = ram_commit;
}
