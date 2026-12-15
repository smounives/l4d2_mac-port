#pragma once

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#define USE_STDC_FOR_SIMD 1
#include "tier0/platform.h"
#include "vphysics_interface.h"
#include "vcollide.h"
#include "vcollide_parse.h"
#include "cmodel.h"
#include "gametrace.h"
#include "vphysics/constraints.h"
#include "vphysics/collision_set.h"
#include "vphysics/object_hash.h"
#include "vphysics/friction.h"
#include "vphysics/player_controller.h"
#include "vphysics/convexhull.h"
#include "vphysics/virtualmesh.h"
#include "vphysics/vehicles.h"
#include "vphysics/performance.h"
#include "vphysics/stats.h"
#include "mathlib/polyhedron.h"

extern "C" {
#include "rt.h"
#include "modules.h"
int havok_load_embedded_images(void);
}

namespace havok_bridge {

extern std::recursive_mutex g_havokMutex;
extern CPU g_havokCpu;

// Initialize the guest Havok VM lazily (idempotent, thread-safe).
bool EnsureGuestInitialized();

// Query one of the 3 top-level VPhysics singletons in vphysics.so.
uint32_t GuestCreateInterface(const char *name);

// Guest heap & stack-frame helpers (must be called under g_havokMutex).
uint32_t GuestAlloc(uint32_t size);
void GuestFree(uint32_t addr);
uint32_t GuestStrdup(const char *s);

struct GuestScratch {
    uint32_t addr;
    explicit GuestScratch(uint32_t sz) : addr(sz ? GuestAlloc(sz) : 0) {}
    ~GuestScratch() {
        if (addr) GuestFree(addr);
    }
    GuestScratch(const GuestScratch &) = delete;
    GuestScratch &operator=(const GuestScratch &) = delete;
};

// Re-entrant guest call primitives (must be called under g_havokMutex).
uint32_t CallU32(uint32_t fn, const uint32_t *args, size_t count);
float CallF32(uint32_t fn, const uint32_t *args, size_t count);
void CallSRet(uint32_t fn, uint32_t sret_guest, const uint32_t *args, size_t count);

inline uint32_t VCallU32(uint32_t obj, int slot, const uint32_t *rest = nullptr, size_t rest_count = 0) {
    uint32_t args[24];
    args[0] = obj;
    for (size_t i = 0; i < rest_count; ++i) args[1 + i] = rest[i];
    uint32_t vtbl = R32(obj);
    return CallU32(R32(vtbl + (uint32_t)slot * 4u), args, 1 + rest_count);
}

inline float VCallF32(uint32_t obj, int slot, const uint32_t *rest = nullptr, size_t rest_count = 0) {
    uint32_t args[24];
    args[0] = obj;
    for (size_t i = 0; i < rest_count; ++i) args[1 + i] = rest[i];
    uint32_t vtbl = R32(obj);
    return CallF32(R32(vtbl + (uint32_t)slot * 4u), args, 1 + rest_count);
}

inline void VCallSRet(uint32_t obj, int slot, uint32_t sret_guest, const uint32_t *rest = nullptr, size_t rest_count = 0) {
    uint32_t args[24];
    args[0] = obj;
    for (size_t i = 0; i < rest_count; ++i) args[1 + i] = rest[i];
    uint32_t vtbl = R32(obj);
    CallSRet(R32(vtbl + (uint32_t)slot * 4u), sret_guest, args, 1 + rest_count);
}

inline uint32_t FloatBits(float f) {
    uint32_t u = 0;
    memcpy(&u, &f, 4);
    return u;
}

inline bool IsGuestAddress(const void *p) {
    if (!p) return false;
    uintptr_t a = reinterpret_cast<uintptr_t>(p);
    uintptr_t base = reinterpret_cast<uintptr_t>(M);
    return a >= base && (a - base) < 0x100000000ULL;
}

template <typename T>
inline T *GuestToHostOpaque(uint32_t g) {
    return g ? reinterpret_cast<T *>(M + g) : nullptr;
}

inline uint32_t HostOpaqueToGuest(const void *p) {
    if (!p || !IsGuestAddress(p)) return 0;
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(M));
}

// Lossless 64-bit host void* <-> 32-bit guest token mapping (for pGameData, ObjectPairHash, etc.).
uint32_t PtrToToken(void *hostPtr);
void *TokenToPtr(uint32_t token);
void PurgeGuestBridgeState();

// Bidirectional wrapper tables for stateful Havok interfaces.
IPhysicsObject *WrapObject(uint32_t guestObj, uint32_t ownerEnv = 0);
IPhysicsObject *WrapNewObject(uint32_t guestObj, uint32_t ownerEnv = 0);
uint32_t UnwrapObject(const IPhysicsObject *hostObj);
bool IsLiveObjectWrapper(const IPhysicsObject *hostObj);
void DropObjectWrapper(uint32_t guestObj);
void DropObjectWrapperExact(uint32_t guestObj, IPhysicsObject *hostObj);

IPhysicsEnvironment *WrapEnvironment(uint32_t guestEnv);
uint32_t UnwrapEnvironment(const IPhysicsEnvironment *hostEnv);
void DropEnvironmentWrapper(uint32_t guestEnv);
void PurgeEnvironmentWrappers(uint32_t guestEnv);

IPhysicsConstraint *WrapConstraint(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapConstraint(const IPhysicsConstraint *hostPtr);
void DropConstraintWrapper(uint32_t guestPtr);

IPhysicsConstraintGroup *WrapConstraintGroup(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapConstraintGroup(const IPhysicsConstraintGroup *hostPtr);
void DropConstraintGroupWrapper(uint32_t guestPtr);

IPhysicsSpring *WrapSpring(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapSpring(const IPhysicsSpring *hostPtr);
void DropSpringWrapper(uint32_t guestPtr);

IPhysicsFluidController *WrapFluidController(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapFluidController(const IPhysicsFluidController *hostPtr);
void DropFluidControllerWrapper(uint32_t guestPtr);

IPhysicsFrictionSnapshot *WrapFrictionSnapshot(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapFrictionSnapshot(const IPhysicsFrictionSnapshot *hostPtr);
void DropFrictionSnapshotWrapper(uint32_t guestPtr);

IPhysicsMotionController *WrapMotionController(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapMotionController(const IPhysicsMotionController *hostPtr);
void DropMotionControllerWrapper(uint32_t guestPtr);

IPhysicsShadowController *WrapShadowController(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapShadowController(const IPhysicsShadowController *hostPtr);
void DropShadowControllerWrapper(uint32_t guestPtr);

IPhysicsPlayerController *WrapPlayerController(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapPlayerController(const IPhysicsPlayerController *hostPtr);
void DropPlayerControllerWrapper(uint32_t guestPtr);

IPhysicsVehicleController *WrapVehicleController(uint32_t guestPtr, uint32_t ownerEnv = 0);
uint32_t UnwrapVehicleController(const IPhysicsVehicleController *hostPtr);
void DropVehicleControllerWrapper(uint32_t guestPtr);

IPhysicsCollisionSet *WrapCollisionSet(uint32_t guestPtr);
uint32_t UnwrapCollisionSet(const IPhysicsCollisionSet *hostPtr);
void DropAllCollisionSetWrappers();

IPhysicsObjectPairHash *WrapObjectPairHash(uint32_t guestPtr);
uint32_t UnwrapObjectPairHash(const IPhysicsObjectPairHash *hostPtr);
void DropObjectPairHashWrapper(uint32_t guestPtr);

ICollisionQuery *WrapCollisionQuery(uint32_t guestPtr);
uint32_t UnwrapCollisionQuery(const ICollisionQuery *hostPtr);
void DropCollisionQueryWrapper(uint32_t guestPtr);

IVPhysicsKeyParser *WrapKeyParser(uint32_t guestPtr, uint32_t ownedKeyBuf = 0);
uint32_t UnwrapKeyParser(const IVPhysicsKeyParser *hostPtr);
void DropKeyParserWrapper(uint32_t guestPtr);

// Scoped ephemeral proxy for synchronous host callbacks (trace filter, convex info, key handler).
class ScopedEphemeralProxy {
public:
    ScopedEphemeralProxy() = default;
    ~ScopedEphemeralProxy();
    uint32_t BindTraceFilter(IPhysicsTraceFilter *cb);
    uint32_t BindConvexInfo(IConvexInfo *cb);
    uint32_t BindKeyHandler(IVPhysicsKeyHandler *cb);
private:
    ScopedEphemeralProxy(const ScopedEphemeralProxy &) = delete;
    ScopedEphemeralProxy &operator=(const ScopedEphemeralProxy &) = delete;
    uint32_t m_addr = 0;
    struct EphemeralSlot *m_slot = nullptr;
};

// Host callback -> guest proxy registration (cached by host callback pointer).
uint32_t ProxyCollisionEvent(IPhysicsCollisionEvent *cb);
uint32_t ProxyObjectEvent(IPhysicsObjectEvent *cb);
uint32_t ProxyConstraintEvent(IPhysicsConstraintEvent *cb);
uint32_t ProxyCollisionSolver(IPhysicsCollisionSolver *cb);
uint32_t ProxyMotionEvent(IMotionEvent *cb);
uint32_t ProxyTraceFilter(IPhysicsTraceFilter *cb);
uint32_t ProxyConvexInfo(IConvexInfo *cb);
uint32_t ProxyGameTrace(IPhysicsGameTrace *cb);
uint32_t ProxyKeyHandler(IVPhysicsKeyHandler *cb);
uint32_t ProxyVirtualMeshEvent(IVirtualMeshEvent *cb);
uint32_t ProxyPlayerControllerEvent(IPhysicsPlayerControllerEvent *cb);

// Scoped host/guest struct bridge for IVPhysicsKeyParser::Parse* unknownKeyHandler callbacks.
struct KeyParseContext {
    uint32_t guestData = 0;
    void *hostData = nullptr;
    void (*syncFromGuest)(uint32_t, void *) = nullptr;
    void (*syncToGuest)(const void *, uint32_t) = nullptr;
    KeyParseContext *prev = nullptr;
};
struct ScopedKeyParse {
    KeyParseContext ctx;
    ScopedKeyParse(uint32_t g, void *h, void (*fromG)(uint32_t, void *), void (*toG)(const void *, uint32_t));
    ~ScopedKeyParse();
};

// Exact 32-bit <-> 64-bit struct marshalers.
void MarshalRayToGuest(const Ray_t &host, uint32_t guestRay, uint32_t guestTransformMat = 0);
void MarshalTraceFromGuest(uint32_t guestTrace, trace_t *host);
void MarshalTraceToGuest(const trace_t *host, uint32_t guestTrace);

void MarshalObjectParamsToGuest(const objectparams_t *host, uint32_t guestParams, uint32_t guestNameStr, uint32_t guestMassCenterVec);
void MarshalFluidParamsToGuest(const fluidparams_t *host, uint32_t guestParams);
void MarshalSolidFromGuest(uint32_t guestSolid, solid_t *host);
void MarshalSolidToGuest(const solid_t *host, uint32_t guestSolid);
void MarshalFluidFromGuest(uint32_t guestFluid, fluid_t *host);
void MarshalFluidToGuest(const fluid_t *host, uint32_t guestFluid);
void MarshalStatsFromGuest(uint32_t guestStats, physics_stats_t *host);

// vcollide_t registry so VCollideUnload / AllocUserData / FreeUserData / KeyParserCreate find exact guest vcollide_t.
void TrackVCollide(vcollide_t *hostVCollide, uint32_t guestVCollide);
uint32_t LookupTrackedVCollide(const vcollide_t *hostVCollide);
void UntrackVCollide(const vcollide_t *hostVCollide);
void SyncVCollideFromGuest(uint32_t guestVCollide, vcollide_t *hostOut);

// Singletons exported via CreateInterface.
IPhysics *GetPhysicsSingleton();
IPhysicsCollision *GetCollisionSingleton();
IPhysicsSurfaceProps *GetSurfacePropsSingleton();

} // namespace havok_bridge
