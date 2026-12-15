#include "havok_vm.h"

namespace havok_bridge {

namespace {

class CHavokCollisionSet final : public IPhysicsCollisionSet {
public:
    explicit CHavokCollisionSet(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    void EnableCollisions(int index0, int index1) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {static_cast<uint32_t>(index0), static_cast<uint32_t>(index1)};
        VCallU32(m_g, 0, a, 2);
    }
    void DisableCollisions(int index0, int index1) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {static_cast<uint32_t>(index0), static_cast<uint32_t>(index1)};
        VCallU32(m_g, 1, a, 2);
    }
    bool ShouldCollide(int index0, int index1) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {static_cast<uint32_t>(index0), static_cast<uint32_t>(index1)};
        return (VCallU32(m_g, 2, a, 2) & 0xffu) != 0;
    }
private:
    uint32_t m_g;
};

class CHavokObjectPairHash final : public IPhysicsObjectPairHash {
public:
    explicit CHavokObjectPairHash(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    ~CHavokObjectPairHash() override = default;

    bool AddObjectPair(void *pObject0, void *pObject1) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {PtrToToken(pObject0), PtrToToken(pObject1)};
        return (VCallU32(m_g, 2, a, 2) & 0xffu) != 0;
    }
    void RemoveObjectPair(void *pObject0, void *pObject1) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {PtrToToken(pObject0), PtrToToken(pObject1)};
        VCallU32(m_g, 3, a, 2);
    }
    bool IsObjectPairInHash(void *pObject0, void *pObject1) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {PtrToToken(pObject0), PtrToToken(pObject1)};
        return (VCallU32(m_g, 4, a, 2) & 0xffu) != 0;
    }
    void RemoveAllPairsForObject(void *pObject0) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {PtrToToken(pObject0)};
        VCallU32(m_g, 5, a, 1);
    }
    bool IsObjectInHash(void *pObject0) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {PtrToToken(pObject0)};
        return (VCallU32(m_g, 6, a, 1) & 0xffu) != 0;
    }
    int GetPairCountForObject(void *pObject0) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {PtrToToken(pObject0)};
        return static_cast<int>(VCallU32(m_g, 7, a, 1));
    }
    int GetPairListForObject(void *pObject0, int nMaxCount, void **ppObjectList) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (nMaxCount <= 0 || !ppObjectList) return 0;
        GuestScratch gs(static_cast<uint32_t>(nMaxCount * 4));
        uint32_t a[3] = {PtrToToken(pObject0), static_cast<uint32_t>(nMaxCount), gs.addr};
        int cnt = static_cast<int>(VCallU32(m_g, 8, a, 3));
        for (int i = 0; i < cnt && i < nMaxCount; ++i) {
            ppObjectList[i] = TokenToPtr(R32(gs.addr + static_cast<uint32_t>(i * 4)));
        }
        return cnt;
    }
private:
    uint32_t m_g;
};

class CHavokPhysicsEnvironment final : public IPhysicsEnvironment {
public:
    explicit CHavokPhysicsEnvironment(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    ~CHavokPhysicsEnvironment() override {
        FlushPendingDeletes();
    }

    void SetDebugOverlay(CreateInterfaceFn) override {}
    IVPhysicsDebugOverlay *GetDebugOverlay() override { return nullptr; }

    void SetGravity(const Vector &gravityVector) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); memcpy(M + gs.addr, &gravityVector, 12);
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 4, a, 1);
    }
    void GetGravity(Vector *pGravityVector) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); uint32_t a[1] = {gs.addr}; VCallU32(m_g, 5, a, 1);
        if (pGravityVector) memcpy(pGravityVector, M + gs.addr, 12);
    }
    void SetAirDensity(float density) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {FloatBits(density)}; VCallU32(m_g, 6, a, 1);
    }
    float GetAirDensity() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return VCallF32(m_g, 7);
    }
    IPhysicsObject *CreatePolyObject(const CPhysCollide *pCollisionModel, int materialIndex, const Vector &position, const QAngle &angles, objectparams_t *pParams) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24 + 44 + 256 + 12);
        uint32_t gPos = gs.addr;
        uint32_t gAng = gPos + 12;
        uint32_t gPar = gAng + 12;
        uint32_t gNam = gPar + 44;
        uint32_t gMco = gNam + 256;
        memcpy(M + gPos, &position, 12);
        memcpy(M + gAng, &angles, 12);
        if (pParams) MarshalObjectParamsToGuest(pParams, gPar, gNam, gMco);
        uint32_t a[5] = {HostOpaqueToGuest(pCollisionModel), static_cast<uint32_t>(materialIndex), gPos, gAng, pParams ? gPar : 0u};
        return WrapNewObject(VCallU32(m_g, 8, a, 5), m_g);
    }
    IPhysicsObject *CreatePolyObjectStatic(const CPhysCollide *pCollisionModel, int materialIndex, const Vector &position, const QAngle &angles, objectparams_t *pParams) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24 + 44 + 256 + 12);
        uint32_t gPos = gs.addr, gAng = gPos + 12, gPar = gAng + 12, gNam = gPar + 44, gMco = gNam + 256;
        memcpy(M + gPos, &position, 12);
        memcpy(M + gAng, &angles, 12);
        if (pParams) MarshalObjectParamsToGuest(pParams, gPar, gNam, gMco);
        uint32_t a[5] = {HostOpaqueToGuest(pCollisionModel), static_cast<uint32_t>(materialIndex), gPos, gAng, pParams ? gPar : 0u};
        return WrapNewObject(VCallU32(m_g, 9, a, 5), m_g);
    }
    IPhysicsObject *CreateSphereObject(float radius, int materialIndex, const Vector &position, const QAngle &angles, objectparams_t *pParams, bool isStatic) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24 + 44 + 256 + 12);
        uint32_t gPos = gs.addr, gAng = gPos + 12, gPar = gAng + 12, gNam = gPar + 44, gMco = gNam + 256;
        memcpy(M + gPos, &position, 12);
        memcpy(M + gAng, &angles, 12);
        if (pParams) MarshalObjectParamsToGuest(pParams, gPar, gNam, gMco);
        uint32_t a[6] = {FloatBits(radius), static_cast<uint32_t>(materialIndex), gPos, gAng, pParams ? gPar : 0u, isStatic ? 1u : 0u};
        return WrapNewObject(VCallU32(m_g, 10, a, 6), m_g);
    }
    void DestroyObject(IPhysicsObject *pObject) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pObject || !IsLiveObjectWrapper(pObject)) return;
        uint32_t go = UnwrapObject(pObject);
        if (!go) return;
        uint32_t a[1] = {go}; VCallU32(m_g, 11, a, 1);
        if (m_deleteQueueEnabled && !m_quickDelete && IsInSimulation()) {
            m_pendingDeletes.push_back({go, pObject});
        } else {
            DropObjectWrapperExact(go, pObject);
        }
    }
    IPhysicsFluidController *CreateFluidController(IPhysicsObject *pFluidObject, fluidparams_t *pParams) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(52);
        if (pParams) MarshalFluidParamsToGuest(pParams, gs.addr);
        uint32_t a[2] = {UnwrapObject(pFluidObject), pParams ? gs.addr : 0u};
        return WrapFluidController(VCallU32(m_g, 12, a, 2), m_g);
    }
    void DestroyFluidController(IPhysicsFluidController *pController) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pController) return;
        uint32_t gf = UnwrapFluidController(pController);
        uint32_t a[1] = {gf}; VCallU32(m_g, 13, a, 1);
        DropFluidControllerWrapper(gf);
    }
    IPhysicsSpring *CreateSpring(IPhysicsObject *pObjectStart, IPhysicsObject *pObjectEnd, springparams_t *pParams) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pObjectStart || !pObjectEnd || !pParams) return nullptr;
        GuestScratch gs(sizeof(springparams_t));
        memcpy(M + gs.addr, pParams, sizeof(*pParams));
        uint32_t a[3] = {UnwrapObject(pObjectStart), UnwrapObject(pObjectEnd), gs.addr};
        return WrapSpring(VCallU32(m_g, 14, a, 3), m_g);
    }
    void DestroySpring(IPhysicsSpring *pSpring) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pSpring) return;
        uint32_t gs = UnwrapSpring(pSpring);
        uint32_t a[1] = {gs}; VCallU32(m_g, 15, a, 1);
        DropSpringWrapper(gs);
    }
    IPhysicsConstraint *CreateRagdollConstraint(IPhysicsObject *pRef, IPhysicsObject *pAtt, IPhysicsConstraintGroup *pGrp, const constraint_ragdollparams_t &ragdoll) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(ragdoll)); memcpy(M + gs.addr, &ragdoll, sizeof(ragdoll));
        uint32_t a[4] = {UnwrapObject(pRef), UnwrapObject(pAtt), UnwrapConstraintGroup(pGrp), gs.addr};
        return WrapConstraint(VCallU32(m_g, 16, a, 4), m_g);
    }
    IPhysicsConstraint *CreateHingeConstraint(IPhysicsObject *pRef, IPhysicsObject *pAtt, IPhysicsConstraintGroup *pGrp, const constraint_hingeparams_t &hinge) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(hinge)); memcpy(M + gs.addr, &hinge, sizeof(hinge));
        uint32_t a[4] = {UnwrapObject(pRef), UnwrapObject(pAtt), UnwrapConstraintGroup(pGrp), gs.addr};
        return WrapConstraint(VCallU32(m_g, 17, a, 4), m_g);
    }
    IPhysicsConstraint *CreateFixedConstraint(IPhysicsObject *pRef, IPhysicsObject *pAtt, IPhysicsConstraintGroup *pGrp, const constraint_fixedparams_t &fixed) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(fixed)); memcpy(M + gs.addr, &fixed, sizeof(fixed));
        uint32_t a[4] = {UnwrapObject(pRef), UnwrapObject(pAtt), UnwrapConstraintGroup(pGrp), gs.addr};
        return WrapConstraint(VCallU32(m_g, 18, a, 4), m_g);
    }
    IPhysicsConstraint *CreateSlidingConstraint(IPhysicsObject *pRef, IPhysicsObject *pAtt, IPhysicsConstraintGroup *pGrp, const constraint_slidingparams_t &sliding) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(sliding)); memcpy(M + gs.addr, &sliding, sizeof(sliding));
        uint32_t a[4] = {UnwrapObject(pRef), UnwrapObject(pAtt), UnwrapConstraintGroup(pGrp), gs.addr};
        return WrapConstraint(VCallU32(m_g, 19, a, 4), m_g);
    }
    IPhysicsConstraint *CreateBallsocketConstraint(IPhysicsObject *pRef, IPhysicsObject *pAtt, IPhysicsConstraintGroup *pGrp, const constraint_ballsocketparams_t &ballsocket) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(ballsocket)); memcpy(M + gs.addr, &ballsocket, sizeof(ballsocket));
        uint32_t a[4] = {UnwrapObject(pRef), UnwrapObject(pAtt), UnwrapConstraintGroup(pGrp), gs.addr};
        return WrapConstraint(VCallU32(m_g, 20, a, 4), m_g);
    }
    IPhysicsConstraint *CreatePulleyConstraint(IPhysicsObject *pRef, IPhysicsObject *pAtt, IPhysicsConstraintGroup *pGrp, const constraint_pulleyparams_t &pulley) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(pulley)); memcpy(M + gs.addr, &pulley, sizeof(pulley));
        uint32_t a[4] = {UnwrapObject(pRef), UnwrapObject(pAtt), UnwrapConstraintGroup(pGrp), gs.addr};
        return WrapConstraint(VCallU32(m_g, 21, a, 4), m_g);
    }
    IPhysicsConstraint *CreateLengthConstraint(IPhysicsObject *pRef, IPhysicsObject *pAtt, IPhysicsConstraintGroup *pGrp, const constraint_lengthparams_t &length) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(length)); memcpy(M + gs.addr, &length, sizeof(length));
        uint32_t a[4] = {UnwrapObject(pRef), UnwrapObject(pAtt), UnwrapConstraintGroup(pGrp), gs.addr};
        return WrapConstraint(VCallU32(m_g, 22, a, 4), m_g);
    }
    void DestroyConstraint(IPhysicsConstraint *pConstraint) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pConstraint) return;
        uint32_t gc = UnwrapConstraint(pConstraint);
        uint32_t a[1] = {gc}; VCallU32(m_g, 23, a, 1);
        DropConstraintWrapper(gc);
    }
    IPhysicsConstraintGroup *CreateConstraintGroup(const constraint_groupparams_t &groupParams) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(groupParams)); memcpy(M + gs.addr, &groupParams, sizeof(groupParams));
        uint32_t a[1] = {gs.addr}; return WrapConstraintGroup(VCallU32(m_g, 24, a, 1), m_g);
    }
    void DestroyConstraintGroup(IPhysicsConstraintGroup *pGroup) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pGroup) return;
        uint32_t gg = UnwrapConstraintGroup(pGroup);
        uint32_t a[1] = {gg}; VCallU32(m_g, 25, a, 1);
        DropConstraintGroupWrapper(gg);
    }
    IPhysicsShadowController *CreateShadowController(IPhysicsObject *pObject, bool allowTranslation, bool allowRotation) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[3] = {UnwrapObject(pObject), allowTranslation ? 1u : 0u, allowRotation ? 1u : 0u};
        return WrapShadowController(VCallU32(m_g, 26, a, 3), m_g);
    }
    void DestroyShadowController(IPhysicsShadowController *pCtrl) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pCtrl) return;
        uint32_t gc = UnwrapShadowController(pCtrl);
        uint32_t a[1] = {gc}; VCallU32(m_g, 27, a, 1);
        DropShadowControllerWrapper(gc);
    }
    IPhysicsPlayerController *CreatePlayerController(IPhysicsObject *pObject) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {UnwrapObject(pObject)};
        return WrapPlayerController(VCallU32(m_g, 28, a, 1), m_g);
    }
    void DestroyPlayerController(IPhysicsPlayerController *pCtrl) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pCtrl) return;
        uint32_t gc = UnwrapPlayerController(pCtrl);
        uint32_t a[1] = {gc}; VCallU32(m_g, 29, a, 1);
        DropPlayerControllerWrapper(gc);
    }
    IPhysicsMotionController *CreateMotionController(IMotionEvent *pHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {ProxyMotionEvent(pHandler)};
        return WrapMotionController(VCallU32(m_g, 30, a, 1), m_g);
    }
    void DestroyMotionController(IPhysicsMotionController *pCtrl) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pCtrl) return;
        uint32_t gc = UnwrapMotionController(pCtrl);
        uint32_t a[1] = {gc}; VCallU32(m_g, 31, a, 1);
        DropMotionControllerWrapper(gc);
    }
    IPhysicsVehicleController *CreateVehicleController(IPhysicsObject *pVehicleBodyObject, const vehicleparams_t &params, unsigned int nVehicleType, IPhysicsGameTrace *pGameTrace) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(vehicleparams_t));
        memcpy(M + gs.addr, &params, sizeof(params));
        uint32_t a[4] = {UnwrapObject(pVehicleBodyObject), gs.addr, nVehicleType, ProxyGameTrace(pGameTrace)};
        return WrapVehicleController(VCallU32(m_g, 32, a, 4), m_g);
    }
    void DestroyVehicleController(IPhysicsVehicleController *pCtrl) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pCtrl) return;
        uint32_t gc = UnwrapVehicleController(pCtrl);
        uint32_t a[1] = {gc}; VCallU32(m_g, 33, a, 1);
        DropVehicleControllerWrapper(gc);
    }
    void SetCollisionSolver(IPhysicsCollisionSolver *pSolver) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {ProxyCollisionSolver(pSolver)};
        VCallU32(m_g, 34, a, 1);
    }
    void Simulate(float deltaTime) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {FloatBits(deltaTime)};
        VCallU32(m_g, 35, a, 1);
    }
    bool IsInSimulation() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 36) & 0xffu) != 0; }
    float GetSimulationTimestep() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 37); }
    void SetSimulationTimestep(float timestep) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(timestep)}; VCallU32(m_g, 38, a, 1); }
    float GetSimulationTime() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 39); }
    void ResetSimulationClock() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 40); }
    float GetNextFrameTime() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 41); }
    void SetCollisionEventHandler(IPhysicsCollisionEvent *pCollisionEvents) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {ProxyCollisionEvent(pCollisionEvents)};
        VCallU32(m_g, 42, a, 1);
    }
    void SetObjectEventHandler(IPhysicsObjectEvent *pObjectEvents) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {ProxyObjectEvent(pObjectEvents)};
        VCallU32(m_g, 43, a, 1);
    }
    void SetConstraintEventHandler(IPhysicsConstraintEvent *pConstraintEvents) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {ProxyConstraintEvent(pConstraintEvents)};
        VCallU32(m_g, 44, a, 1);
    }
    void SetQuickDelete(bool bQuick) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        m_quickDelete = bQuick;
        uint32_t a[1] = {bQuick ? 1u : 0u}; VCallU32(m_g, 45, a, 1);
        if (bQuick) FlushPendingDeletes();
    }
    int GetActiveObjectCount() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return static_cast<int>(VCallU32(m_g, 46)); }
    void GetActiveObjects(IPhysicsObject **pOutputObjectList) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        int cnt = GetActiveObjectCount();
        if (cnt <= 0 || !pOutputObjectList) return;
        GuestScratch gs(static_cast<uint32_t>(cnt * 4));
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 47, a, 1);
        for (int i = 0; i < cnt; ++i) pOutputObjectList[i] = WrapObject(R32(gs.addr + static_cast<uint32_t>(i * 4)), m_g);
    }
    const IPhysicsObject **GetObjectList(int *pOutputObjectCount) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gcnt(4);
        W32(gcnt.addr, 0);
        uint32_t a[1] = {gcnt.addr};
        uint32_t gArr = VCallU32(m_g, 48, a, 1);
        int cnt = static_cast<int>(R32(gcnt.addr));
        if (pOutputObjectCount) *pOutputObjectCount = cnt;
        auto &slot = m_objListSlots[m_objListNext++ & (kObjListSlots - 1)];
        slot.resize(static_cast<size_t>(cnt > 0 ? cnt : 0));
        for (int i = 0; i < cnt; ++i) {
            slot[i] = gArr ? WrapObject(R32(gArr + static_cast<uint32_t>(i * 4)), m_g) : nullptr;
        }
        return cnt > 0 ? slot.data() : nullptr;
    }
    bool TransferObject(IPhysicsObject *pObject, IPhysicsEnvironment *pDestinationEnvironment) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t go = UnwrapObject(pObject);
        uint32_t dstEnv = UnwrapEnvironment(pDestinationEnvironment);
        uint32_t a[2] = {go, dstEnv};
        bool ok = (VCallU32(m_g, 49, a, 2) & 0xffu) != 0;
        if (ok && go && dstEnv) WrapObject(go, dstEnv);
        return ok;
    }
    void CleanupDeleteList() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        VCallU32(m_g, 50);
        FlushPendingDeletes();
    }
    void EnableDeleteQueue(bool enable) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        m_deleteQueueEnabled = enable;
        uint32_t a[1] = {enable ? 1u : 0u};
        VCallU32(m_g, 51, a, 1);
        if (!enable) FlushPendingDeletes();
    }

    bool Save(const physsaveparams_t &) override { return false; }
    void PreRestore(const physprerestoreparams_t &) override {}
    bool Restore(const physrestoreparams_t &) override { return false; }
    void PostRestore() override {}

    bool IsCollisionModelUsed(CPhysCollide *pCollide) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        return (VCallU32(m_g, 56, a, 1) & 0xffu) != 0;
    }
    void TraceRay(const Ray_t &ray, unsigned int fMask, IPhysicsTraceFilter *pTraceFilter, trace_t *pTrace) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(256);
        uint32_t gRay = (gs.addr + 15u) & ~15u;
        uint32_t gMat = gRay + 80;
        uint32_t gTr = gMat + 48;
        MarshalRayToGuest(ray, gRay, gMat);
        memset(M + gTr, 0, 84);
        ScopedEphemeralProxy tfProxy;
        uint32_t a[4] = {gRay, fMask, tfProxy.BindTraceFilter(pTraceFilter), gTr};
        VCallU32(m_g, 57, a, 4);
        if (pTrace) MarshalTraceFromGuest(gTr, pTrace);
    }
    void SweepCollideable(const CPhysCollide *pCollide, const Vector &vecAbsStart, const Vector &vecAbsEnd, const QAngle &vecAngles, unsigned int fMask, IPhysicsTraceFilter *pTraceFilter, trace_t *pTrace) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(128);
        memcpy(M + gs.addr + 0, &vecAbsStart, 12);
        memcpy(M + gs.addr + 12, &vecAbsEnd, 12);
        memcpy(M + gs.addr + 24, &vecAngles, 12);
        uint32_t gTr = gs.addr + 36;
        memset(M + gTr, 0, 84);
        ScopedEphemeralProxy tfProxy;
        uint32_t a[7] = {HostOpaqueToGuest(pCollide), gs.addr, gs.addr + 12, gs.addr + 24, fMask, tfProxy.BindTraceFilter(pTraceFilter), gTr};
        VCallU32(m_g, 58, a, 7);
        if (pTrace) MarshalTraceFromGuest(gTr, pTrace);
    }
    void GetPerformanceSettings(physics_performanceparams_t *pOutput) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(physics_performanceparams_t));
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 59, a, 1);
        if (pOutput) memcpy(pOutput, M + gs.addr, sizeof(*pOutput));
    }
    void SetPerformanceSettings(const physics_performanceparams_t *pSettings) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(physics_performanceparams_t));
        if (pSettings) memcpy(M + gs.addr, pSettings, sizeof(*pSettings));
        uint32_t a[1] = {pSettings ? gs.addr : 0u}; VCallU32(m_g, 60, a, 1);
    }
    void ReadStats(physics_stats_t *pOutput) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(72);
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 61, a, 1);
        if (pOutput) MarshalStatsFromGuest(gs.addr, pOutput);
    }
    void ClearStats() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 62); }
    unsigned int GetObjectSerializeSize(IPhysicsObject *pObject) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {UnwrapObject(pObject)}; return VCallU32(m_g, 63, a, 1);
    }
    void SerializeObjectToBuffer(IPhysicsObject *pObject, unsigned char *pBuffer, unsigned int bufferSize) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pBuffer || !bufferSize) return;
        GuestScratch gs(bufferSize);
        uint32_t a[3] = {UnwrapObject(pObject), gs.addr, bufferSize};
        VCallU32(m_g, 64, a, 3);
        memcpy(pBuffer, M + gs.addr, bufferSize);
    }
    IPhysicsObject *UnserializeObjectFromBuffer(void *pGameData, unsigned char *pBuffer, unsigned int bufferSize, bool enableCollisions) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(bufferSize ? bufferSize : 4);
        if (pBuffer && bufferSize) memcpy(M + gs.addr, pBuffer, bufferSize);
        uint32_t a[4] = {PtrToToken(pGameData), gs.addr, bufferSize, enableCollisions ? 1u : 0u};
        return WrapNewObject(VCallU32(m_g, 65, a, 4), m_g);
    }
    void EnableConstraintNotify(bool bEnable) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {bEnable ? 1u : 0u}; VCallU32(m_g, 66, a, 1); }
    void DebugCheckContacts() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 67); }
    void SetAlternateGravity(const Vector &gravityVector) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); memcpy(M + gs.addr, &gravityVector, 12);
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 68, a, 1);
    }
    void GetAlternateGravity(Vector *pGravityVector) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); uint32_t a[1] = {gs.addr}; VCallU32(m_g, 69, a, 1);
        if (pGravityVector) memcpy(pGravityVector, M + gs.addr, 12);
    }
    float GetDeltaFrameTime(int maxTicks) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {static_cast<uint32_t>(maxTicks)}; return VCallF32(m_g, 70, a, 1);
    }
    void ForceObjectsToSleep(IPhysicsObject **pList, int listCount) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (listCount <= 0 || !pList) return;
        GuestScratch gs(static_cast<uint32_t>(listCount * 4));
        for (int i = 0; i < listCount; ++i) W32(gs.addr + static_cast<uint32_t>(i * 4), UnwrapObject(pList[i]));
        uint32_t a[2] = {gs.addr, static_cast<uint32_t>(listCount)};
        VCallU32(m_g, 71, a, 2);
    }
    void Connect(IPhysics2World *) override {}
    void SimulateAsyncBegin(float deltaTime) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {FloatBits(deltaTime)}; VCallU32(m_g, 73, a, 1);
    }
    void SimulateAsyncEnd() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 74); }
private:
    struct PendingDeleteObj {
        uint32_t guest;
        IPhysicsObject *host;
    };
    void FlushPendingDeletes() {
        if (m_pendingDeletes.empty()) return;
        std::vector<PendingDeleteObj> pending;
        pending.swap(m_pendingDeletes);
        for (const PendingDeleteObj &item : pending) {
            DropObjectWrapperExact(item.guest, item.host);
        }
    }
    uint32_t m_g;
    bool m_deleteQueueEnabled = false;
    bool m_quickDelete = false;
    std::vector<PendingDeleteObj> m_pendingDeletes;
    static constexpr int kObjListSlots = 8;
    mutable std::vector<const IPhysicsObject *> m_objListSlots[kObjListSlots];
    mutable int m_objListNext = 0;
};

static std::unordered_map<uint32_t, CHavokPhysicsEnvironment *> g_envTab;
static std::unordered_map<uint32_t, CHavokCollisionSet *> g_csetTab;
static std::unordered_map<uint32_t, CHavokObjectPairHash *> g_hashTab;

} // namespace

IPhysicsEnvironment *WrapEnvironment(uint32_t g) {
    if (!g) return nullptr;
    auto it = g_envTab.find(g);
    if (it != g_envTab.end()) return it->second;
    auto *w = new CHavokPhysicsEnvironment(g);
    g_envTab[g] = w;
    return w;
}
uint32_t UnwrapEnvironment(const IPhysicsEnvironment *h) {
    return h ? static_cast<const CHavokPhysicsEnvironment *>(h)->Guest() : 0;
}
void DropEnvironmentWrapper(uint32_t g) {
    auto it = g_envTab.find(g);
    if (it != g_envTab.end()) {
        delete it->second;
        g_envTab.erase(it);
    }
}

IPhysicsCollisionSet *WrapCollisionSet(uint32_t g) {
    if (!g) return nullptr;
    auto it = g_csetTab.find(g);
    if (it != g_csetTab.end()) return it->second;
    auto *w = new CHavokCollisionSet(g);
    g_csetTab[g] = w;
    return w;
}
uint32_t UnwrapCollisionSet(const IPhysicsCollisionSet *h) {
    return h ? static_cast<const CHavokCollisionSet *>(h)->Guest() : 0;
}
void DropAllCollisionSetWrappers() {
    for (auto &kv : g_csetTab) {
        delete kv.second;
    }
    g_csetTab.clear();
}

IPhysicsObjectPairHash *WrapObjectPairHash(uint32_t g) {
    if (!g) return nullptr;
    auto it = g_hashTab.find(g);
    if (it != g_hashTab.end()) return it->second;
    auto *w = new CHavokObjectPairHash(g);
    g_hashTab[g] = w;
    return w;
}
uint32_t UnwrapObjectPairHash(const IPhysicsObjectPairHash *h) {
    return h ? static_cast<const CHavokObjectPairHash *>(h)->Guest() : 0;
}
void DropObjectPairHashWrapper(uint32_t g) {
    auto it = g_hashTab.find(g);
    if (it != g_hashTab.end()) {
        delete it->second;
        g_hashTab.erase(it);
    }
}

} // namespace havok_bridge
