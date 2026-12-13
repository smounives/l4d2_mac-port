#include "havok_vm.h"

#include <cstdio>
#include <cstdlib>
#include <unordered_map>

namespace havok_bridge {

std::recursive_mutex g_havokMutex;
CPU g_havokCpu;

static bool g_initialized = false;
static bool g_initFailed = false;
static uint32_t g_createIfaceFn = 0;

// Guard to keep CPU callee-saved regs and guest stack pointer valid across re-entrant callbacks.
struct CpuFrameGuard {
    uint32_t esp, ebx, esi, edi, ebp, eip;
    explicit CpuFrameGuard(CPU &c)
        : esp(c.esp), ebx(c.ebx), esi(c.esi), edi(c.edi), ebp(c.ebp), eip(c.eip) {}
    ~CpuFrameGuard() {
        g_havokCpu.esp = esp;
        g_havokCpu.ebx = ebx;
        g_havokCpu.esi = esi;
        g_havokCpu.edi = edi;
        g_havokCpu.ebp = ebp;
        g_havokCpu.eip = eip;
    }
};

static int g_guestCallDepth = 0;

struct ScopedGuestEnter {
    ScopedGuestEnter() {
        if (g_guestCallDepth++ == 0) rt_guest_enter();
    }
    ~ScopedGuestEnter() {
        if (--g_guestCallDepth == 0) rt_guest_leave();
    }
};

uint32_t CallU32(uint32_t fn, const uint32_t *args, size_t count) {
    ScopedGuestEnter guestEnter;
    CpuFrameGuard guard(g_havokCpu);
    uint32_t sp = g_havokCpu.esp - 16u;
    sp -= ((sp - (uint32_t)count * 4u) & 15u);
    g_havokCpu.esp = sp;
    for (size_t i = count; i > 0; --i) {
        PUSH(&g_havokCpu, args[i - 1]);
    }
    PUSH(&g_havokCpu, RT_RETURN_SENTINEL);
    rt_dispatch(&g_havokCpu, fn);
    return g_havokCpu.eax;
}

float CallF32(uint32_t fn, const uint32_t *args, size_t count) {
    ScopedGuestEnter guestEnter;
    CpuFrameGuard guard(g_havokCpu);
    uint32_t sp = g_havokCpu.esp - 16u;
    sp -= ((sp - (uint32_t)count * 4u) & 15u);
    g_havokCpu.esp = sp;
    for (size_t i = count; i > 0; --i) {
        PUSH(&g_havokCpu, args[i - 1]);
    }
    PUSH(&g_havokCpu, RT_RETURN_SENTINEL);
    rt_dispatch(&g_havokCpu, fn);
    return static_cast<float>(fpop(&g_havokCpu));
}

void CallSRet(uint32_t fn, uint32_t sret_guest, const uint32_t *args, size_t count) {
    ScopedGuestEnter guestEnter;
    CpuFrameGuard guard(g_havokCpu);
    size_t total = count + 1;
    uint32_t sp = g_havokCpu.esp - 16u;
    sp -= ((sp - (uint32_t)total * 4u) & 15u);
    g_havokCpu.esp = sp;
    for (size_t i = count; i > 0; --i) {
        PUSH(&g_havokCpu, args[i - 1]);
    }
    PUSH(&g_havokCpu, sret_guest);
    PUSH(&g_havokCpu, RT_RETURN_SENTINEL);
    rt_dispatch(&g_havokCpu, fn);
}

uint32_t GuestAlloc(uint32_t size) {
    uint32_t a = rt_alloc(size ? size : 4u);
    if (!a) {
        fprintf(stderr, "vphysics_havok: GuestAlloc(%u) failed\n", size);
        abort();
    }
    return a;
}

void GuestFree(uint32_t addr) {
    if (addr) rt_free(addr);
}

uint32_t GuestStrdup(const char *s) {
    if (!s) return 0;
    size_t len = strlen(s) + 1;
    uint32_t addr = GuestAlloc(static_cast<uint32_t>(len));
    memcpy(M + addr, s, len);
    return addr;
}

// -----------------------------------------------------------------------------
// Lossless 64-bit host pointer <-> 32-bit token mapping
// -----------------------------------------------------------------------------
static std::unordered_map<void *, uint32_t> g_ptrToTok;
static std::unordered_map<uint32_t, void *> g_tokToPtr;
static uint32_t g_nextToken = 0x91000001u;

uint32_t PtrToToken(void *hostPtr) {
    if (!hostPtr) return 0;
    auto it = g_ptrToTok.find(hostPtr);
    if (it != g_ptrToTok.end()) return it->second;
    uint32_t tok = g_nextToken;
    while (tok == 0 || g_tokToPtr.count(tok)) {
        tok += 2u;
    }
    g_nextToken = tok + 2u;
    g_ptrToTok[hostPtr] = tok;
    g_tokToPtr[tok] = hostPtr;
    return tok;
}

void *TokenToPtr(uint32_t token) {
    if (!token) return nullptr;
    auto it = g_tokToPtr.find(token);
    return (it != g_tokToPtr.end()) ? it->second : nullptr;
}

// -----------------------------------------------------------------------------
// Struct Marshalers (exact i386 Linux <-> ARM64 macOS offsets verified via clang)
// -----------------------------------------------------------------------------

void MarshalRayToGuest(const Ray_t &host, uint32_t guestRay, uint32_t guestTransformMat) {
    memset(M + guestRay, 0, 80);
    // VectorAligned m_Start (+0), m_Delta (+16), m_StartOffset (+32), m_Extents (+48)
    memcpy(M + guestRay + 0, &host.m_Start, 16);
    memcpy(M + guestRay + 16, &host.m_Delta, 16);
    memcpy(M + guestRay + 32, &host.m_StartOffset, 16);
    memcpy(M + guestRay + 48, &host.m_Extents, 16);
    if (host.m_pWorldAxisTransform && guestTransformMat) {
        memcpy(M + guestTransformMat, host.m_pWorldAxisTransform, sizeof(matrix3x4_t));
        W32(guestRay + 64, guestTransformMat);
    } else {
        W32(guestRay + 64, 0);
    }
    W8(guestRay + 68, host.m_IsRay ? 1 : 0);
    W8(guestRay + 69, host.m_IsSwept ? 1 : 0);
}

void MarshalTraceFromGuest(uint32_t guestTrace, trace_t *host) {
    // CBaseTrace (first 56 bytes) is layout-identical between i386 and ARM64.
    memcpy(static_cast<CBaseTrace *>(host), M + guestTrace, 56);
    host->fractionleftsolid = *reinterpret_cast<const float *>(M + guestTrace + 56);
    uint32_t nameGuest = R32(guestTrace + 60);
    host->surface.name = nameGuest ? reinterpret_cast<const char *>(M + nameGuest) : nullptr;
    host->surface.surfaceProps = static_cast<short>(R16(guestTrace + 64));
    host->surface.flags = R16(guestTrace + 66);
    host->hitgroup = static_cast<int>(R32(guestTrace + 68));
    host->physicsbone = static_cast<short>(R16(guestTrace + 72));
    host->pad = static_cast<short>(R16(guestTrace + 74));
    host->m_pEnt = nullptr; // VPhysics never sets CBaseEntity*
    host->hitbox = static_cast<int>(R32(guestTrace + 80));
}

void MarshalTraceToGuest(const trace_t *host, uint32_t guestTrace) {
    memset(M + guestTrace, 0, 84);
    memcpy(M + guestTrace, static_cast<const CBaseTrace *>(host), 56);
    *reinterpret_cast<float *>(M + guestTrace + 56) = host->fractionleftsolid;
    // surface.name can be left 0 or mapped if inside M
    uint32_t nameGuest = IsGuestAddress(host->surface.name) ? HostOpaqueToGuest(host->surface.name) : 0;
    W32(guestTrace + 60, nameGuest);
    W16(guestTrace + 64, static_cast<uint16_t>(host->surface.surfaceProps));
    W16(guestTrace + 66, host->surface.flags);
    W32(guestTrace + 68, static_cast<uint32_t>(host->hitgroup));
    W16(guestTrace + 72, static_cast<uint16_t>(host->physicsbone));
    W16(guestTrace + 74, static_cast<uint16_t>(host->pad));
    W32(guestTrace + 76, 0);
    W32(guestTrace + 80, static_cast<uint32_t>(host->hitbox));
}

void MarshalObjectParamsToGuest(const objectparams_t *host, uint32_t guestParams, uint32_t guestNameStr, uint32_t guestMassCenterVec) {
    memset(M + guestParams, 0, 44);
    if (!host) return;
    if (host->massCenterOverride && guestMassCenterVec) {
        memcpy(M + guestMassCenterVec, host->massCenterOverride, sizeof(Vector));
        W32(guestParams + 0, guestMassCenterVec);
    }
    *reinterpret_cast<float *>(M + guestParams + 4) = host->mass;
    *reinterpret_cast<float *>(M + guestParams + 8) = host->inertia;
    *reinterpret_cast<float *>(M + guestParams + 12) = host->damping;
    *reinterpret_cast<float *>(M + guestParams + 16) = host->rotdamping;
    *reinterpret_cast<float *>(M + guestParams + 20) = host->rotInertiaLimit;
    if (host->pName && guestNameStr) {
        size_t len = strlen(host->pName);
        if (len > 255) len = 255;
        memcpy(M + guestNameStr, host->pName, len);
        M[guestNameStr + len] = 0;
        W32(guestParams + 24, guestNameStr);
    }
    W32(guestParams + 28, PtrToToken(host->pGameData));
    *reinterpret_cast<float *>(M + guestParams + 32) = host->volume;
    *reinterpret_cast<float *>(M + guestParams + 36) = host->dragCoefficient;
    W8(guestParams + 40, host->enableCollisions ? 1 : 0);
}

void MarshalFluidParamsToGuest(const fluidparams_t *host, uint32_t guestParams) {
    memset(M + guestParams, 0, 52);
    if (!host) return;
    memcpy(M + guestParams + 0, &host->surfacePlane, 16);
    memcpy(M + guestParams + 16, &host->currentVelocity, 12);
    *reinterpret_cast<float *>(M + guestParams + 28) = host->damping;
    *reinterpret_cast<float *>(M + guestParams + 32) = host->torqueFactor;
    *reinterpret_cast<float *>(M + guestParams + 36) = host->viscosityFactor;
    W32(guestParams + 40, PtrToToken(host->pGameData));
    W8(guestParams + 44, host->useAerodynamics ? 1 : 0);
    W32(guestParams + 48, static_cast<uint32_t>(host->contents));
}

void MarshalSolidFromGuest(uint32_t guestSolid, solid_t *host) {
    memset(host, 0, sizeof(*host));
    memcpy(host->name, M + guestSolid + 0, 512);
    memcpy(host->parent, M + guestSolid + 512, 512);
    memcpy(host->surfaceprop, M + guestSolid + 1024, 512);
    memcpy(&host->massCenterOverride, M + guestSolid + 1536, sizeof(Vector));
    host->index = static_cast<int>(R32(guestSolid + 1548));
    host->contents = static_cast<int>(R32(guestSolid + 1552));
    // objectparams_t at +1556 (44 bytes)
    uint32_t gMcoPtr = R32(guestSolid + 1556);
    if (gMcoPtr == 0) {
        host->params.massCenterOverride = nullptr;
    } else if (gMcoPtr == guestSolid + 1536) {
        host->params.massCenterOverride = &host->massCenterOverride;
    } else if ((gMcoPtr & 1u) != 0) {
        host->params.massCenterOverride = static_cast<Vector *>(TokenToPtr(gMcoPtr));
    } else {
        memcpy(&host->massCenterOverride, M + gMcoPtr, sizeof(Vector));
        host->params.massCenterOverride = &host->massCenterOverride;
    }
    host->params.mass = *reinterpret_cast<const float *>(M + guestSolid + 1560);
    host->params.inertia = *reinterpret_cast<const float *>(M + guestSolid + 1564);
    host->params.damping = *reinterpret_cast<const float *>(M + guestSolid + 1568);
    host->params.rotdamping = *reinterpret_cast<const float *>(M + guestSolid + 1572);
    host->params.rotInertiaLimit = *reinterpret_cast<const float *>(M + guestSolid + 1576);
    uint32_t gNamePtr = R32(guestSolid + 1580);
    if (gNamePtr == 0) {
        host->params.pName = nullptr;
    } else if (gNamePtr == guestSolid + 0) {
        host->params.pName = host->name;
    } else if ((gNamePtr & 1u) != 0) {
        host->params.pName = static_cast<const char *>(TokenToPtr(gNamePtr));
    } else {
        const char *gn = reinterpret_cast<const char *>(M + gNamePtr);
        size_t len = strnlen(gn, sizeof(host->name) - 1);
        memcpy(host->name, gn, len);
        host->name[len] = 0;
        host->params.pName = host->name;
    }
    host->params.pGameData = TokenToPtr(R32(guestSolid + 1584));
    host->params.volume = *reinterpret_cast<const float *>(M + guestSolid + 1588);
    host->params.dragCoefficient = *reinterpret_cast<const float *>(M + guestSolid + 1592);
    host->params.enableCollisions = (R8(guestSolid + 1596) != 0);
}

void MarshalSolidToGuest(const solid_t *host, uint32_t guestSolid) {
    memset(M + guestSolid, 0, 1600);
    memcpy(M + guestSolid + 0, host->name, 512);
    memcpy(M + guestSolid + 512, host->parent, 512);
    memcpy(M + guestSolid + 1024, host->surfaceprop, 512);
    memcpy(M + guestSolid + 1536, &host->massCenterOverride, sizeof(Vector));
    W32(guestSolid + 1548, static_cast<uint32_t>(host->index));
    W32(guestSolid + 1552, static_cast<uint32_t>(host->contents));
    MarshalObjectParamsToGuest(&host->params, guestSolid + 1556, 0, 0);
    if (host->params.massCenterOverride == &host->massCenterOverride) {
        W32(guestSolid + 1556, guestSolid + 1536);
    } else if (host->params.massCenterOverride != nullptr) {
        W32(guestSolid + 1556, PtrToToken(const_cast<Vector *>(host->params.massCenterOverride)));
    }
    if (host->params.pName == host->name) {
        W32(guestSolid + 1580, guestSolid + 0);
    } else if (host->params.pName != nullptr) {
        W32(guestSolid + 1580, PtrToToken(const_cast<char *>(host->params.pName)));
    }
}

void MarshalFluidFromGuest(uint32_t guestFluid, fluid_t *host) {
    host->index = static_cast<int>(R32(guestFluid + 0));
    memcpy(host->surfaceprop, M + guestFluid + 4, 512);
    memcpy(&host->params.surfacePlane, M + guestFluid + 516, 16);
    memcpy(&host->params.currentVelocity, M + guestFluid + 532, 12);
    host->params.damping = *reinterpret_cast<const float *>(M + guestFluid + 544);
    host->params.torqueFactor = *reinterpret_cast<const float *>(M + guestFluid + 548);
    host->params.viscosityFactor = *reinterpret_cast<const float *>(M + guestFluid + 552);
    host->params.pGameData = TokenToPtr(R32(guestFluid + 556));
    host->params.useAerodynamics = (R8(guestFluid + 560) != 0);
    host->params.contents = static_cast<int>(R32(guestFluid + 564));
}

void MarshalFluidToGuest(const fluid_t *host, uint32_t guestFluid) {
    memset(M + guestFluid, 0, 568);
    W32(guestFluid + 0, static_cast<uint32_t>(host->index));
    memcpy(M + guestFluid + 4, host->surfaceprop, 512);
    MarshalFluidParamsToGuest(&host->params, guestFluid + 516);
}

void MarshalStatsFromGuest(uint32_t guestStats, physics_stats_t *host) {
    host->maxRescueSpeed = *reinterpret_cast<const float *>(M + guestStats + 0);
    host->maxSpeedGain = *reinterpret_cast<const float *>(M + guestStats + 4);
    host->impactSysNum = static_cast<int>(R32(guestStats + 8));
    host->impactCounter = static_cast<int>(R32(guestStats + 12));
    host->impactSumSys = static_cast<int>(R32(guestStats + 16));
    host->impactHardRescueCount = static_cast<int>(R32(guestStats + 20));
    host->impactRescueAfterCount = static_cast<int>(R32(guestStats + 24));
    host->impactDelayedCount = static_cast<int>(R32(guestStats + 28));
    host->impactCollisionChecks = static_cast<int>(R32(guestStats + 32));
    host->impactStaticCount = static_cast<int>(R32(guestStats + 36));
    double energy = 0.0;
    memcpy(&energy, M + guestStats + 40, 8);
    host->totalEnergyDestroyed = energy;
    host->collisionPairsTotal = static_cast<int>(R32(guestStats + 48));
    host->collisionPairsCreated = static_cast<int>(R32(guestStats + 52));
    host->collisionPairsDestroyed = static_cast<int>(R32(guestStats + 56));
    host->potentialCollisionsObjectVsObject = static_cast<int>(R32(guestStats + 60));
    host->potentialCollisionsObjectVsWorld = static_cast<int>(R32(guestStats + 64));
    host->frictionEventsProcessed = static_cast<int>(R32(guestStats + 68));
}

// -----------------------------------------------------------------------------
// vcollide_t tracking
// -----------------------------------------------------------------------------
struct VCollideRecord {
    uint32_t guestVCollide;
    CPhysCollide **hostSolids;
};
static std::unordered_map<const vcollide_t *, VCollideRecord> g_vcollides;

void TrackVCollide(vcollide_t *hostVCollide, uint32_t guestVCollide) {
    SyncVCollideFromGuest(guestVCollide, hostVCollide);
}

void SyncVCollideFromGuest(uint32_t guestVCollide, vcollide_t *hostOut) {
    uint32_t word0 = R32(guestVCollide + 0);
    uint16_t solidCount = static_cast<uint16_t>(word0 & 0x7fffu);
    uint16_t isPacked = static_cast<uint16_t>((word0 >> 15) & 1u);
    uint16_t descSize = static_cast<uint16_t>((word0 >> 16) & 0xffffu);

    uint32_t guestSolidsArr = R32(guestVCollide + 4);
    uint32_t guestKV = R32(guestVCollide + 8);
    uint32_t guestUserData = R32(guestVCollide + 12);

    auto &rec = g_vcollides[hostOut];
    rec.guestVCollide = guestVCollide;
    if (rec.hostSolids) {
        delete[] rec.hostSolids;
        rec.hostSolids = nullptr;
    }
    if (solidCount > 0 && guestSolidsArr) {
        rec.hostSolids = new CPhysCollide *[solidCount];
        for (uint16_t i = 0; i < solidCount; ++i) {
            uint32_t g = R32(guestSolidsArr + i * 4u);
            rec.hostSolids[i] = GuestToHostOpaque<CPhysCollide>(g);
        }
    }
    hostOut->solidCount = solidCount;
    hostOut->isPacked = isPacked;
    hostOut->descSize = descSize;
    hostOut->solids = rec.hostSolids;
    hostOut->pKeyValues = guestKV ? reinterpret_cast<char *>(M + guestKV) : nullptr;
    hostOut->pUserData = guestUserData ? reinterpret_cast<void *>(M + guestUserData) : nullptr;
}

uint32_t LookupTrackedVCollide(const vcollide_t *hostVCollide) {
    auto it = g_vcollides.find(hostVCollide);
    return (it != g_vcollides.end()) ? it->second.guestVCollide : 0;
}

void UntrackVCollide(const vcollide_t *hostVCollide) {
    auto it = g_vcollides.find(hostVCollide);
    if (it != g_vcollides.end()) {
        delete[] it->second.hostSolids;
        if (it->second.guestVCollide) GuestFree(it->second.guestVCollide);
        g_vcollides.erase(it);
    }
}

// -----------------------------------------------------------------------------
// Guest Initialization
// -----------------------------------------------------------------------------
bool EnsureGuestInitialized() {
    std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
    if (g_initialized) return true;
    if (g_initFailed) return false;

    if (rt_init() || havok_load_embedded_images() || rt_map(0x70000000u, 0x800000u)) {
        fprintf(stderr, "vphysics_havok: failed to map guest VM\n");
        g_initFailed = true;
        return false;
    }

    rt_cpu_reset(&g_havokCpu);
    g_havokCpu.esp = 0x70800000u;

    uint32_t argv = GuestAlloc(8);
    uint32_t prog = GuestStrdup("vphysics_havok");
    W32(argv, prog);
    W32(argv + 4, 0);
    rt_loader_set_arguments(1, argv, 0);

    const GuestModule *vphys = rt_find_module("vphysics.so");
    if (!vphys || rt_initialize_module(&g_havokCpu, vphys)) {
        fprintf(stderr, "vphysics_havok: failed to initialize guest vphysics.so\n");
        g_initFailed = true;
        return false;
    }
    g_createIfaceFn = rt_module_symbol(vphys, "CreateInterface");
    if (!g_createIfaceFn) {
        fprintf(stderr, "vphysics_havok: CreateInterface missing in vphysics.so\n");
        g_initFailed = true;
        return false;
    }
    g_initialized = true;
    return true;
}

uint32_t GuestCreateInterface(const char *name) {
    std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
    if (!EnsureGuestInitialized()) return 0;
    GuestScratch nameBuf(static_cast<uint32_t>(strlen(name) + 1));
    memcpy(M + nameBuf.addr, name, strlen(name) + 1);
    GuestScratch rcBuf(4);
    W32(rcBuf.addr, 0xffffffffu);
    uint32_t args[2] = {nameBuf.addr, rcBuf.addr};
    uint32_t iface = CallU32(g_createIfaceFn, args, 2);
    return iface;
}

// -----------------------------------------------------------------------------
// Guest Callback Proxy / Trampoline System
// -----------------------------------------------------------------------------

enum CallbackKind : uint32_t {
    CB_COLLISION_EVENT = 1,
    CB_OBJECT_EVENT,
    CB_CONSTRAINT_EVENT,
    CB_COLLISION_SOLVER,
    CB_MOTION_EVENT,
    CB_TRACE_FILTER,
    CB_CONVEX_INFO,
    CB_GAME_TRACE,
    CB_KEY_HANDLER,
    CB_VIRTUAL_MESH_EVENT,
    CB_PLAYER_CTRL_EVENT,
    CB_FACTORY,
};

struct ProxyRecord {
    CallbackKind kind;
    void *hostPtr;
    uint32_t guestProxy;
};

struct ProxyKey {
    CallbackKind kind;
    void *hostPtr;
    bool operator==(const ProxyKey &o) const { return kind == o.kind && hostPtr == o.hostPtr; }
};

struct ProxyKeyHash {
    size_t operator()(const ProxyKey &k) const {
        return (static_cast<size_t>(k.kind) * 1315423911u) ^ reinterpret_cast<uintptr_t>(k.hostPtr);
    }
};

struct EphemeralSlot {
    ProxyRecord rec;
    uint32_t addr;
};

struct VMBuf { uint32_t addr = 0; size_t cap = 0; };
static std::unordered_map<uint32_t, VMBuf> g_vmVertBufs;
static std::unordered_map<uint32_t, VMBuf> g_vmHullBufs;

static std::unordered_map<ProxyKey, ProxyRecord, ProxyKeyHash> g_cbProxies;
static std::unordered_map<uint32_t, ProxyRecord *> g_cbByProxyAddr;
static uint32_t g_vtables[16] = {0};

void PurgeGuestBridgeState() {
    for (auto &kv : g_vmVertBufs) {
        if (kv.second.addr) GuestFree(kv.second.addr);
    }
    g_vmVertBufs.clear();
    for (auto &kv : g_vmHullBufs) {
        if (kv.second.addr) GuestFree(kv.second.addr);
    }
    g_vmHullBufs.clear();
    for (auto &kv : g_cbProxies) {
        g_cbByProxyAddr.erase(kv.second.guestProxy);
        if (kv.second.guestProxy) GuestFree(kv.second.guestProxy);
    }
    g_cbProxies.clear();
    g_ptrToTok.clear();
    g_tokToPtr.clear();
}

// Guest IPhysicsCollisionData wrapper for collision event callbacks.
class GuestCollisionDataAdapter final : public IPhysicsCollisionData {
public:
    explicit GuestCollisionDataAdapter(uint32_t guestData) : m_g(guestData) {}
    void GetSurfaceNormal(Vector &out) override {
        uint32_t gvec = GuestAlloc(12);
        VCallU32(m_g, 0, &gvec, 1);
        memcpy(&out, M + gvec, 12);
        GuestFree(gvec);
    }
    void GetContactPoint(Vector &out) override {
        uint32_t gvec = GuestAlloc(12);
        VCallU32(m_g, 1, &gvec, 1);
        memcpy(&out, M + gvec, 12);
        GuestFree(gvec);
    }
    void GetContactSpeed(Vector &out) override {
        uint32_t gvec = GuestAlloc(12);
        VCallU32(m_g, 2, &gvec, 1);
        memcpy(&out, M + gvec, 12);
        GuestFree(gvec);
    }
private:
    uint32_t m_g;
};

static KeyParseContext *g_activeKeyParse = nullptr;

ScopedKeyParse::ScopedKeyParse(uint32_t g, void *h, void (*fromG)(uint32_t, void *), void (*toG)(const void *, uint32_t)) {
    ctx.guestData = g;
    ctx.hostData = h;
    ctx.syncFromGuest = fromG;
    ctx.syncToGuest = toG;
    ctx.prev = g_activeKeyParse;
    g_activeKeyParse = &ctx;
}

ScopedKeyParse::~ScopedKeyParse() {
    if (g_activeKeyParse == &ctx) {
        g_activeKeyParse = ctx.prev;
    }
}

static uint32_t MakeVTable(int numSlots, const char *prefix) {
    uint32_t vtbl = GuestAlloc(static_cast<uint32_t>(numSlots * 4));
    char sym[64];
    for (int i = 0; i < numSlots; ++i) {
        snprintf(sym, sizeof(sym), "havok_cb_%s_%d", prefix, i);
        W32(vtbl + i * 4u, rt_dynamic_import(sym));
    }
    return vtbl;
}

static int HandleCallback(CPU *c, const char *name) {
    if (strcmp(name, "havok_cb_appfactory") == 0) {
        uint32_t pRetCode = R32(c->esp + 8);
        if (pRetCode) W32(pRetCode, 1u); // IFACE_FAILED
        c->eax = 0;
        return 1;
    }
    if (strncmp(name, "havok_cb_", 9) != 0) return 0;
    const char *p = name + 9;
    uint32_t proxyAddr = R32(c->esp + 4);
    auto it = g_cbByProxyAddr.find(proxyAddr);
    if (it == g_cbByProxyAddr.end()) {
        c->eax = 0;
        return 1;
    }
    ProxyRecord *rec = it->second;
    uint32_t arg1 = R32(c->esp + 8);
    uint32_t arg2 = R32(c->esp + 12);
    uint32_t arg3 = R32(c->esp + 16);
    uint32_t arg4 = R32(c->esp + 20);
    uint32_t arg5 = R32(c->esp + 24);
    uint32_t arg6 = R32(c->esp + 28);

    // Extract slot number after last '_'
    const char *under = strrchr(p, '_');
    int slot = under ? atoi(under + 1) : -1;

    switch (rec->kind) {
        case CB_COLLISION_EVENT: {
            auto *ev = static_cast<IPhysicsCollisionEvent *>(rec->hostPtr);
            switch (slot) {
                case 0: // PreCollision(vcollisionevent_t *)
                case 1: { // PostCollision(vcollisionevent_t *)
                    vcollisionevent_t hostEv{};
                    hostEv.pObjects[0] = WrapObject(R32(arg1 + 0));
                    hostEv.pObjects[1] = WrapObject(R32(arg1 + 4));
                    hostEv.surfaceProps[0] = static_cast<int>(R32(arg1 + 8));
                    hostEv.surfaceProps[1] = static_cast<int>(R32(arg1 + 12));
                    hostEv.isCollision = (R8(arg1 + 16) != 0);
                    hostEv.isShadowCollision = (R8(arg1 + 17) != 0);
                    hostEv.deltaCollisionTime = *reinterpret_cast<const float *>(M + arg1 + 20);
                    hostEv.collisionSpeed = *reinterpret_cast<const float *>(M + arg1 + 24);
                    uint32_t gInternal = R32(arg1 + 28);
                    GuestCollisionDataAdapter adapter(gInternal);
                    hostEv.pInternalData = gInternal ? &adapter : nullptr;
                    if (slot == 0) ev->PreCollision(&hostEv);
                    else ev->PostCollision(&hostEv);
                    break;
                }
                case 2: { // Friction(pObject, float energy, int surf0, int surf1, IPhysicsCollisionData *)
                    float energy;
                    memcpy(&energy, M + c->esp + 12, 4);
                    GuestCollisionDataAdapter adapter(arg5);
                    ev->Friction(WrapObject(arg1), energy, static_cast<int>(arg3), static_cast<int>(arg4), arg5 ? &adapter : nullptr);
                    break;
                }
                case 3: { // StartTouch
                    GuestCollisionDataAdapter adapter(arg3);
                    ev->StartTouch(WrapObject(arg1), WrapObject(arg2), arg3 ? &adapter : nullptr);
                    break;
                }
                case 4: { // EndTouch
                    GuestCollisionDataAdapter adapter(arg3);
                    ev->EndTouch(WrapObject(arg1), WrapObject(arg2), arg3 ? &adapter : nullptr);
                    break;
                }
                case 5: // FluidStartTouch
                    ev->FluidStartTouch(WrapObject(arg1), WrapFluidController(arg2));
                    break;
                case 6: // FluidEndTouch
                    ev->FluidEndTouch(WrapObject(arg1), WrapFluidController(arg2));
                    break;
                case 7: // PostSimulationFrame
                    ev->PostSimulationFrame();
                    break;
                case 8: // ObjectEnterTrigger
                    ev->ObjectEnterTrigger(WrapObject(arg1), WrapObject(arg2));
                    break;
                case 9: // ObjectLeaveTrigger
                    ev->ObjectLeaveTrigger(WrapObject(arg1), WrapObject(arg2));
                    break;
                default: break;
            }
            c->eax = 0;
            return 1;
        }
        case CB_OBJECT_EVENT: {
            auto *ev = static_cast<IPhysicsObjectEvent *>(rec->hostPtr);
            if (slot == 0) ev->ObjectWake(WrapObject(arg1));
            else if (slot == 1) ev->ObjectSleep(WrapObject(arg1));
            c->eax = 0;
            return 1;
        }
        case CB_CONSTRAINT_EVENT: {
            auto *ev = static_cast<IPhysicsConstraintEvent *>(rec->hostPtr);
            if (slot == 0) ev->ConstraintBroken(WrapConstraint(arg1));
            c->eax = 0;
            return 1;
        }
        case CB_COLLISION_SOLVER: {
            auto *sv = static_cast<IPhysicsCollisionSolver *>(rec->hostPtr);
            switch (slot) {
                case 0: { // ShouldCollide(obj0, obj1, gdata0, gdata1, cache0&, cache1&)
                    PhysicsCollisionRulesCache_t c0{}, c1{};
                    if (arg5) memcpy(&c0, M + arg5, sizeof(c0));
                    if (arg6) memcpy(&c1, M + arg6, sizeof(c1));
                    c->eax = static_cast<uint32_t>(sv->ShouldCollide(
                        WrapObject(arg1), WrapObject(arg2),
                        TokenToPtr(arg3), TokenToPtr(arg4), c0, c1));
                    return 1;
                }
                case 1: { // ShouldSolvePenetration(obj0, obj1, gdata0, gdata1, float dt)
                    float dt;
                    memcpy(&dt, &arg5, 4);
                    c->eax = static_cast<uint32_t>(sv->ShouldSolvePenetration(
                        WrapObject(arg1), WrapObject(arg2),
                        TokenToPtr(arg3), TokenToPtr(arg4), dt));
                    return 1;
                }
                case 2: // ShouldFreezeObject(obj)
                    c->eax = sv->ShouldFreezeObject(WrapObject(arg1)) ? 1u : 0u;
                    return 1;
                case 3: // AdditionalCollisionChecksThisTick(int currentChecksDone)
                    c->eax = static_cast<uint32_t>(
                        sv->AdditionalCollisionChecksThisTick(static_cast<int>(arg1)));
                    return 1;
                case 4: { // ShouldFreezeContacts(IPhysicsObject **list, int count)
                    int cnt = static_cast<int>(arg2);
                    std::vector<IPhysicsObject *> objs(static_cast<size_t>(cnt > 0 ? cnt : 0));
                    if (arg1 && cnt > 0) {
                        for (int i = 0; i < cnt; ++i) objs[i] = WrapObject(R32(arg1 + i * 4u));
                    }
                    c->eax = sv->ShouldFreezeContacts(objs.data(), cnt) ? 1u : 0u;
                    return 1;
                }
                default: c->eax = 1; return 1;
            }
        }
        case CB_MOTION_EVENT: {
            auto *me = static_cast<IMotionEvent *>(rec->hostPtr);
            if (slot == 0) {
                float dt;
                memcpy(&dt, &arg3, 4);
                Vector speed(0, 0, 0), rot(0, 0, 0);
                uint32_t res = static_cast<uint32_t>(me->Simulate(
                    WrapMotionController(arg1), WrapObject(arg2), dt, speed, rot));
                memcpy(M + arg4, &speed, 12);
                memcpy(M + arg5, &rot, 12);
                c->eax = res;
            }
            return 1;
        }
        case CB_TRACE_FILTER: {
            auto *tf = static_cast<IPhysicsTraceFilter *>(rec->hostPtr);
            if (slot == 0) {
                c->eax = tf->ShouldHitObject(WrapObject(arg1), static_cast<int>(arg2)) ? 1u : 0u;
            } else if (slot == 1) {
                c->eax = static_cast<uint32_t>(tf->GetTraceType());
            }
            return 1;
        }
        case CB_CONVEX_INFO: {
            auto *ci = static_cast<IConvexInfo *>(rec->hostPtr);
            if (slot == 0) c->eax = ci->GetContents(arg1);
            return 1;
        }
        case CB_GAME_TRACE: {
            auto *gt = static_cast<IPhysicsGameTrace *>(rec->hostPtr);
            if (slot == 0 || slot == 1) {
                Ray_t hostRay;
                memcpy(&hostRay.m_Start, M + arg1 + 0, 16);
                memcpy(&hostRay.m_Delta, M + arg1 + 16, 16);
                memcpy(&hostRay.m_StartOffset, M + arg1 + 32, 16);
                memcpy(&hostRay.m_Extents, M + arg1 + 48, 16);
                uint32_t gMat = R32(arg1 + 64);
                matrix3x4_t mat;
                if (gMat) {
                    memcpy(&mat, M + gMat, sizeof(mat));
                    hostRay.m_pWorldAxisTransform = &mat;
                } else {
                    hostRay.m_pWorldAxisTransform = nullptr;
                }
                hostRay.m_IsRay = (R8(arg1 + 68) != 0);
                hostRay.m_IsSwept = (R8(arg1 + 69) != 0);
                trace_t tr;
                memset(&tr, 0, sizeof(tr));
                if (slot == 0) gt->VehicleTraceRay(hostRay, TokenToPtr(arg2), &tr);
                else gt->VehicleTraceRayWithWater(hostRay, TokenToPtr(arg2), &tr);
                MarshalTraceToGuest(&tr, arg3);
            } else if (slot == 2) {
                Vector pt;
                memcpy(&pt, M + arg1, 12);
                c->eax = gt->VehiclePointInWater(pt) ? 1u : 0u;
                return 1;
            }
            c->eax = 0;
            return 1;
        }
        case CB_KEY_HANDLER: {
            auto *kh = static_cast<IVPhysicsKeyHandler *>(rec->hostPtr);
            KeyParseContext *match = nullptr;
            for (KeyParseContext *k = g_activeKeyParse; k; k = k->prev) {
                if (k->guestData == arg1 && k->hostData) { match = k; break; }
            }
            void *hostData = match ? match->hostData : TokenToPtr(arg1);
            if (slot == 0) {
                if (match && match->syncFromGuest) match->syncFromGuest(arg1, hostData);
                kh->ParseKeyValue(hostData,
                                  arg2 ? reinterpret_cast<const char *>(M + arg2) : nullptr,
                                  arg3 ? reinterpret_cast<const char *>(M + arg3) : nullptr);
            } else if (slot == 1) {
                kh->SetDefaults(hostData);
            }
            if (match && match->syncToGuest) match->syncToGuest(hostData, arg1);
            c->eax = 0;
            return 1;
        }
        case CB_VIRTUAL_MESH_EVENT: {
            auto *vm = static_cast<IVirtualMeshEvent *>(rec->hostPtr);
            if (slot == 0) {
                // i386 virtualmeshlist_t: pVerts(+0), indexCount(+4), triangleCount(+8), vertexCount(+12),
                // surfacePropsIndex(+16), pHull(+20), indices(+24).
                // Host GetVirtualMesh sets pList->pVerts / pList->pHull pointers.
                virtualmeshlist_t list{};
                list.indexCount = static_cast<int>(R32(arg2 + 4));
                list.triangleCount = static_cast<int>(R32(arg2 + 8));
                list.vertexCount = static_cast<int>(R32(arg2 + 12));
                list.surfacePropsIndex = static_cast<int>(R32(arg2 + 16));
                vm->GetVirtualMesh(TokenToPtr(arg1), &list);
                auto ensureBuf = [](std::unordered_map<uint32_t, VMBuf> &map, uint32_t key, size_t needed) -> uint32_t {
                    VMBuf &b = map[key];
                    if (needed > b.cap) {
                        if (b.addr) GuestFree(b.addr);
                        size_t allocSz = needed < 4096u ? 4096u : needed;
                        b.addr = GuestAlloc(static_cast<uint32_t>(allocSz));
                        b.cap = allocSz;
                    }
                    return b.addr;
                };
                uint32_t gVerts = 0, gHull = 0;
                if (list.pVerts && list.vertexCount > 0) {
                    size_t vBytes = static_cast<size_t>(list.vertexCount) * sizeof(Vector);
                    gVerts = ensureBuf(g_vmVertBufs, proxyAddr, vBytes);
                    memcpy(M + gVerts, list.pVerts, vBytes);
                }
                if (list.pHull) {
                    // Retail IVP virtual mesh outer hull header (fn_15a08c10):
                    // [0] u8 hullCount, followed by hullCount * 5-byte headers {u8 vertCount, ..., u8 triCount, ...}
                    // and then per-hull vertCount * 4 bytes + triCount * 2 bytes.
                    const byte *p = list.pHull;
                    uint32_t count = p[0];
                    size_t hullBytes = 4u + static_cast<size_t>(count) * 5u;
                    for (uint32_t i = 0; i < count; ++i) {
                        const byte *hdr = p + 4u + i * 5u;
                        hullBytes += static_cast<size_t>(hdr[0]) * 4u + static_cast<size_t>(hdr[2]) * 2u;
                    }
                    gHull = ensureBuf(g_vmHullBufs, proxyAddr, hullBytes);
                    memcpy(M + gHull, list.pHull, hullBytes);
                }
                W32(arg2 + 0, gVerts);
                W32(arg2 + 4, static_cast<uint32_t>(list.indexCount));
                W32(arg2 + 8, static_cast<uint32_t>(list.triangleCount));
                W32(arg2 + 12, static_cast<uint32_t>(list.vertexCount));
                W32(arg2 + 16, static_cast<uint32_t>(list.surfacePropsIndex));
                W32(arg2 + 20, gHull);
                memcpy(M + arg2 + 24, list.indices, sizeof(list.indices));
            } else if (slot == 1) {
                Vector mins, maxs;
                vm->GetWorldspaceBounds(TokenToPtr(arg1), &mins, &maxs);
                memcpy(M + arg2, &mins, 12);
                memcpy(M + arg3, &maxs, 12);
            } else if (slot == 2) {
                Vector center;
                memcpy(&center, M + arg2, 12);
                float radius;
                memcpy(&radius, &arg3, 4);
                virtualmeshtrianglelist_t list{};
                vm->GetTrianglesInSphere(TokenToPtr(arg1), center, radius, &list);
                memcpy(M + arg4, &list, sizeof(list));
            }
            c->eax = 0;
            return 1;
        }
        case CB_PLAYER_CTRL_EVENT: {
            auto *pe = static_cast<IPhysicsPlayerControllerEvent *>(rec->hostPtr);
            if (slot == 0) {
                Vector target;
                memcpy(&target, M + arg2, 12);
                c->eax = pe->ShouldMoveTo(WrapObject(arg1), target) ? 1u : 0u;
            }
            return 1;
        }
        default:
            c->eax = 0;
            return 1;
    }
}

static int havok_callback_shim(CPU *c, const char *name) {
    return HandleCallback(c, name);
}
RT_SHIM_PROVIDER(havok_callback_shim)

static uint32_t EnsureProxy(CallbackKind kind, void *hostPtr, int numSlots, const char *prefix) {
    if (!hostPtr) return 0;
    ProxyKey key{kind, hostPtr};
    auto it = g_cbProxies.find(key);
    if (it != g_cbProxies.end()) {
        return it->second.guestProxy;
    }
    if (!g_vtables[kind]) {
        g_vtables[kind] = MakeVTable(numSlots, prefix);
    }
    uint32_t proxy = GuestAlloc(8);
    W32(proxy, g_vtables[kind]);
    W32(proxy + 4, 0);
    auto &rec = g_cbProxies[key];
    rec.kind = kind;
    rec.hostPtr = hostPtr;
    rec.guestProxy = proxy;
    g_cbByProxyAddr[proxy] = &rec;
    return proxy;
}

ScopedEphemeralProxy::~ScopedEphemeralProxy() {
    if (m_addr) {
        g_cbByProxyAddr.erase(m_addr);
        GuestFree(m_addr);
        m_addr = 0;
    }
    delete m_slot;
    m_slot = nullptr;
}

static uint32_t BindEphemeral(ScopedEphemeralProxy *self, uint32_t &addrOut, EphemeralSlot *&slotOut,
                              CallbackKind kind, void *hostPtr, int numSlots, const char *prefix) {
    if (!hostPtr) return 0;
    if (!g_vtables[kind]) {
        g_vtables[kind] = MakeVTable(numSlots, prefix);
    }
    uint32_t proxy = GuestAlloc(8);
    W32(proxy, g_vtables[kind]);
    W32(proxy + 4, 0);
    slotOut = new EphemeralSlot{{kind, hostPtr, proxy}, proxy};
    addrOut = proxy;
    g_cbByProxyAddr[proxy] = &slotOut->rec;
    return proxy;
}

uint32_t ScopedEphemeralProxy::BindTraceFilter(IPhysicsTraceFilter *cb) {
    return BindEphemeral(this, m_addr, m_slot, CB_TRACE_FILTER, cb, 2, "tracef");
}
uint32_t ScopedEphemeralProxy::BindConvexInfo(IConvexInfo *cb) {
    return BindEphemeral(this, m_addr, m_slot, CB_CONVEX_INFO, cb, 1, "cvxinf");
}
uint32_t ScopedEphemeralProxy::BindKeyHandler(IVPhysicsKeyHandler *cb) {
    return BindEphemeral(this, m_addr, m_slot, CB_KEY_HANDLER, cb, 2, "keyh");
}

uint32_t ProxyCollisionEvent(IPhysicsCollisionEvent *cb) { return EnsureProxy(CB_COLLISION_EVENT, cb, 10, "collev"); }
uint32_t ProxyObjectEvent(IPhysicsObjectEvent *cb) { return EnsureProxy(CB_OBJECT_EVENT, cb, 2, "objev"); }
uint32_t ProxyConstraintEvent(IPhysicsConstraintEvent *cb) { return EnsureProxy(CB_CONSTRAINT_EVENT, cb, 1, "cstev"); }
uint32_t ProxyCollisionSolver(IPhysicsCollisionSolver *cb) { return EnsureProxy(CB_COLLISION_SOLVER, cb, 5, "solver"); }
uint32_t ProxyMotionEvent(IMotionEvent *cb) { return EnsureProxy(CB_MOTION_EVENT, cb, 1, "motion"); }
uint32_t ProxyTraceFilter(IPhysicsTraceFilter *cb) { return EnsureProxy(CB_TRACE_FILTER, cb, 2, "tracef"); }
uint32_t ProxyConvexInfo(IConvexInfo *cb) { return EnsureProxy(CB_CONVEX_INFO, cb, 1, "cvxinf"); }
uint32_t ProxyGameTrace(IPhysicsGameTrace *cb) { return EnsureProxy(CB_GAME_TRACE, cb, 3, "gametr"); }
uint32_t ProxyKeyHandler(IVPhysicsKeyHandler *cb) { return EnsureProxy(CB_KEY_HANDLER, cb, 2, "keyh"); }
uint32_t ProxyVirtualMeshEvent(IVirtualMeshEvent *cb) { return EnsureProxy(CB_VIRTUAL_MESH_EVENT, cb, 3, "vmesh"); }
uint32_t ProxyPlayerControllerEvent(IPhysicsPlayerControllerEvent *cb) { return EnsureProxy(CB_PLAYER_CTRL_EVENT, cb, 1, "plrev"); }

} // namespace havok_bridge
