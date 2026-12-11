#include "rt.h"
#include "modules.h"
#include <stddef.h>
#include <stdint.h>

// Headless stubs for optional PE / native-plugin / frame-timing hooks referenced by core runtime files.

gfn rt_pe_lookup(uint32_t target) {
    (void)target;
    return NULL;
}

void rt_pe_forget(uint32_t address, uint64_t length) {
    (void)address;
    (void)length;
}

const RtPeImage *rt_pe_image_named(const char *name) {
    (void)name;
    return NULL;
}

int rt_pe_file_matches(const RtPeImage *image, const char *host_path) {
    (void)image;
    (void)host_path;
    return 0;
}

int rt_native_plugin_open(const char *guest_path, uint32_t mode, uint32_t *handle) {
    (void)guest_path;
    (void)mode;
    if (handle) *handle = 0;
    return 0;
}

int rt_native_plugin_symbol(uint32_t handle, const char *name, uint32_t *address) {
    (void)handle;
    (void)name;
    if (address) *address = 0;
    return 0;
}

int rt_native_plugin_close(uint32_t handle, int *result) {
    (void)handle;
    if (result) *result = -1;
    return 0;
}
