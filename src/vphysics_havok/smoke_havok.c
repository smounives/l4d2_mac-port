#include "rt.h"
#include "modules.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

extern int havok_load_embedded_images(void);

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (rt_init()) {
        fprintf(stderr, "rt_init failed\n");
        return 1;
    }
    if (havok_load_embedded_images()) {
        fprintf(stderr, "havok_load_embedded_images failed\n");
        return 1;
    }
    if (rt_map(0x70000000u, 0x800000u)) {
        fprintf(stderr, "stack map failed\n");
        return 1;
    }

    CPU cpu;
    rt_cpu_reset(&cpu);
    cpu.esp = 0x70800000u;

    uint32_t argv = rt_alloc(8);
    uint32_t prog = rt_guest_strdup("vphysics_havok");
    W32(argv, prog);
    W32(argv + 4, 0);
    rt_loader_set_arguments(1, argv, 0);

    const GuestModule *vphys = rt_find_module("vphysics.so");
    assert(vphys != NULL);
    if (rt_initialize_module(&cpu, vphys)) {
        fprintf(stderr, "rt_initialize_module(vphysics.so) failed\n");
        return 1;
    }

    uint32_t create_iface = rt_module_symbol(vphys, "CreateInterface");
    assert(create_iface != 0);

    uint32_t rc_addr = rt_alloc(4);
    const char *names[] = {"VPhysics031", "VPhysicsCollision007", "VPhysicsSurfaceProps001"};
    uint32_t ifaces[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        uint32_t name_g = rt_guest_strdup(names[i]);
        W32(rc_addr, 0xffffffffu);
        uint32_t args[2] = {name_g, rc_addr};
        ifaces[i] = rt_invoke(&cpu, create_iface, args, 2);
        int32_t rc = (int32_t)R32(rc_addr);
        printf("CreateInterface(%s) -> %#x (rc=%d)\n", names[i], ifaces[i], rc);
        assert(ifaces[i] != 0 && rc == 0);
        rt_free(name_g);
    }
    rt_free(rc_addr);

    // Call IPhysicsCollision::BBoxToCollide(const Vector &mins, const Vector &maxs) (slot 30)
    uint32_t vec_g = rt_alloc(24);
    float mins[3] = {-10.0f, -10.0f, -10.0f};
    float maxs[3] = { 10.0f,  10.0f,  10.0f};
    memcpy(GPTR(vec_g), mins, 12);
    memcpy(GPTR(vec_g + 12), maxs, 12);

    uint32_t coll_vtbl = R32(ifaces[1]);
    uint32_t bbox_fn = R32(coll_vtbl + 30u * 4u);
    uint32_t bbox_args[3] = {ifaces[1], vec_g, vec_g + 12u};
    uint32_t collide = rt_invoke(&cpu, bbox_fn, bbox_args, 3);
    printf("BBoxToCollide -> %#x\n", collide);
    assert(collide != 0);

    // Call IPhysicsCollision::CollideVolume(CPhysCollide *pCollide) (slot 21) -> float in x87 ST0
    uint32_t vol_fn = R32(coll_vtbl + 21u * 4u);
    uint32_t vol_args[2] = {ifaces[1], collide};
    rt_invoke(&cpu, vol_fn, vol_args, 2);
    double vol = fpop(&cpu);
    printf("CollideVolume([-10,10]^3) = %.3f\n", vol);
    assert(fabs(vol - 8000.0) < 1.0);

    rt_free(vec_g);
    printf("SMOKE_HAVOK_PASS\n");
    return 0;
}
