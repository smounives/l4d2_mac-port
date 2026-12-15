#include "havok_vm.h"
#include <algorithm>
#include <unordered_set>
#include <vector>

namespace havok_bridge {

namespace {

// -----------------------------------------------------------------------------
// Forward-declared wrapper classes for sub-objects returned by IPhysicsObject / IPhysicsEnvironment
// -----------------------------------------------------------------------------

class CHavokPhysicsObject final : public IPhysicsObject {
public:
    explicit CHavokPhysicsObject(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }

    ~CHavokPhysicsObject() override = default;

    bool IsStatic() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 2) & 0xffu) != 0; }
    bool IsAsleep() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 3) & 0xffu) != 0; }
    bool IsTrigger() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 4) & 0xffu) != 0; }
    bool IsFluid() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 5) & 0xffu) != 0; }
    bool IsHinged() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 6) & 0xffu) != 0; }
    bool IsCollisionEnabled() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 7) & 0xffu) != 0; }
    bool IsGravityEnabled() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 8) & 0xffu) != 0; }
    bool IsDragEnabled() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 9) & 0xffu) != 0; }
    bool IsMotionEnabled() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 10) & 0xffu) != 0; }
    bool IsMoveable() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 11) & 0xffu) != 0; }
    bool IsAttachedToConstraint(bool bExternalOnly) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {bExternalOnly ? 1u : 0u};
        return (VCallU32(m_g, 12, a, 1) & 0xffu) != 0;
    }

    void EnableCollisions(bool enable) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {enable ? 1u : 0u}; VCallU32(m_g, 13, a, 1); }
    void EnableGravity(bool enable) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {enable ? 1u : 0u}; VCallU32(m_g, 14, a, 1); }
    void EnableDrag(bool enable) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {enable ? 1u : 0u}; VCallU32(m_g, 15, a, 1); }
    void EnableMotion(bool enable) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {enable ? 1u : 0u}; VCallU32(m_g, 16, a, 1); }

    void SetGameData(void *pGameData) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {PtrToToken(pGameData)};
        VCallU32(m_g, 17, a, 1);
    }
    void *GetGameData() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return TokenToPtr(VCallU32(m_g, 18));
    }

    void SetGameFlags(unsigned short userFlags) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {userFlags}; VCallU32(m_g, 19, a, 1); }
    unsigned short GetGameFlags() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return static_cast<unsigned short>(VCallU32(m_g, 20)); }
    void SetGameIndex(unsigned short gameIndex) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {gameIndex}; VCallU32(m_g, 21, a, 1); }
    unsigned short GetGameIndex() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return static_cast<unsigned short>(VCallU32(m_g, 22)); }
    void SetCallbackFlags(unsigned short callbackflags) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {callbackflags}; VCallU32(m_g, 23, a, 1); }
    unsigned short GetCallbackFlags() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return static_cast<unsigned short>(VCallU32(m_g, 24)); }

    void Wake() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 25); }
    void Sleep() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 26); }
    void RecheckCollisionFilter() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 27); }
    void RecheckContactPoints() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 28); }

    void SetMass(float mass) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(mass)}; VCallU32(m_g, 29, a, 1); }
    float GetMass() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 30); }
    float GetInvMass() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 31); }
    Vector GetInertia() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12);
        VCallSRet(m_g, 32, gs.addr);
        Vector out; memcpy(&out, M + gs.addr, 12); return out;
    }
    Vector GetInvInertia() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12);
        VCallSRet(m_g, 33, gs.addr);
        Vector out; memcpy(&out, M + gs.addr, 12); return out;
    }
    void SetInertia(const Vector &inertia) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); memcpy(M + gs.addr, &inertia, 12);
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 34, a, 1);
    }
    void SetDamping(const float *speed, const float *rot) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(8);
        uint32_t ps = 0, pr = 0;
        if (speed) { memcpy(M + gs.addr, speed, 4); ps = gs.addr; }
        if (rot) { memcpy(M + gs.addr + 4, rot, 4); pr = gs.addr + 4; }
        uint32_t a[2] = {ps, pr}; VCallU32(m_g, 35, a, 2);
    }
    void GetDamping(float *speed, float *rot) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(8);
        uint32_t a[2] = {speed ? gs.addr : 0u, rot ? gs.addr + 4 : 0u};
        VCallU32(m_g, 36, a, 2);
        if (speed) memcpy(speed, M + gs.addr, 4);
        if (rot) memcpy(rot, M + gs.addr + 4, 4);
    }
    void SetDragCoefficient(float *pDrag, float *pAngularDrag) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(8);
        uint32_t pd = 0, pa = 0;
        if (pDrag) { memcpy(M + gs.addr, pDrag, 4); pd = gs.addr; }
        if (pAngularDrag) { memcpy(M + gs.addr + 4, pAngularDrag, 4); pa = gs.addr + 4; }
        uint32_t a[2] = {pd, pa}; VCallU32(m_g, 37, a, 2);
    }
    void SetBuoyancyRatio(float ratio) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(ratio)}; VCallU32(m_g, 38, a, 1); }
    int GetMaterialIndex() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return static_cast<int>(VCallU32(m_g, 39)); }
    void SetMaterialIndex(int materialIndex) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {static_cast<uint32_t>(materialIndex)}; VCallU32(m_g, 40, a, 1); }
    unsigned int GetContents() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallU32(m_g, 41); }
    void SetContents(unsigned int contents) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {contents}; VCallU32(m_g, 42, a, 1); }
    float GetSphereRadius() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 43); }
    void SetSphereRadius(float radius) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(radius)}; VCallU32(m_g, 44, a, 1); }
    float GetEnergy() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 45); }
    Vector GetMassCenterLocalSpace() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12);
        VCallSRet(m_g, 46, gs.addr);
        Vector out; memcpy(&out, M + gs.addr, 12); return out;
    }
    void SetPosition(const Vector &worldPosition, const QAngle &angles, bool isTeleport) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &worldPosition, 12);
        memcpy(M + gs.addr + 12, &angles, 12);
        uint32_t a[3] = {gs.addr, gs.addr + 12, isTeleport ? 1u : 0u};
        VCallU32(m_g, 47, a, 3);
    }
    void SetPositionMatrix(const matrix3x4_t &matrix, bool isTeleport) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(matrix3x4_t));
        memcpy(M + gs.addr, &matrix, sizeof(matrix));
        uint32_t a[2] = {gs.addr, isTeleport ? 1u : 0u};
        VCallU32(m_g, 48, a, 2);
    }
    void GetPosition(Vector *worldPosition, QAngle *angles) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        uint32_t a[2] = {worldPosition ? gs.addr : 0u, angles ? gs.addr + 12 : 0u};
        VCallU32(m_g, 49, a, 2);
        if (worldPosition) memcpy(worldPosition, M + gs.addr, 12);
        if (angles) memcpy(angles, M + gs.addr + 12, 12);
    }
    void GetPositionMatrix(matrix3x4_t *positionMatrix) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(matrix3x4_t));
        uint32_t a[1] = {gs.addr};
        VCallU32(m_g, 50, a, 1);
        if (positionMatrix) memcpy(positionMatrix, M + gs.addr, sizeof(matrix3x4_t));
    }
    void SetVelocity(const Vector *velocity, const AngularImpulse *angularVelocity) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        if (velocity) memcpy(M + gs.addr, velocity, 12);
        if (angularVelocity) memcpy(M + gs.addr + 12, angularVelocity, 12);
        uint32_t a[2] = {velocity ? gs.addr : 0u, angularVelocity ? gs.addr + 12 : 0u};
        VCallU32(m_g, 51, a, 2);
    }
    void SetVelocityInstantaneous(const Vector *velocity, const AngularImpulse *angularVelocity) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        if (velocity) memcpy(M + gs.addr, velocity, 12);
        if (angularVelocity) memcpy(M + gs.addr + 12, angularVelocity, 12);
        uint32_t a[2] = {velocity ? gs.addr : 0u, angularVelocity ? gs.addr + 12 : 0u};
        VCallU32(m_g, 52, a, 2);
    }
    void GetVelocity(Vector *velocity, AngularImpulse *angularVelocity) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        uint32_t a[2] = {velocity ? gs.addr : 0u, angularVelocity ? gs.addr + 12 : 0u};
        VCallU32(m_g, 53, a, 2);
        if (velocity) memcpy(velocity, M + gs.addr, 12);
        if (angularVelocity) memcpy(angularVelocity, M + gs.addr + 12, 12);
    }
    void AddVelocity(const Vector *velocity, const AngularImpulse *angularVelocity) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        if (velocity) memcpy(M + gs.addr, velocity, 12);
        if (angularVelocity) memcpy(M + gs.addr + 12, angularVelocity, 12);
        uint32_t a[2] = {velocity ? gs.addr : 0u, angularVelocity ? gs.addr + 12 : 0u};
        VCallU32(m_g, 54, a, 2);
    }
    void GetVelocityAtPoint(const Vector &worldPosition, Vector *pVelocity) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &worldPosition, 12);
        uint32_t a[2] = {gs.addr, pVelocity ? gs.addr + 12 : 0u};
        VCallU32(m_g, 55, a, 2);
        if (pVelocity) memcpy(pVelocity, M + gs.addr + 12, 12);
    }
    void GetImplicitVelocity(Vector *velocity, AngularImpulse *angularVelocity) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        uint32_t a[2] = {velocity ? gs.addr : 0u, angularVelocity ? gs.addr + 12 : 0u};
        VCallU32(m_g, 56, a, 2);
        if (velocity) memcpy(velocity, M + gs.addr, 12);
        if (angularVelocity) memcpy(angularVelocity, M + gs.addr + 12, 12);
    }
    void LocalToWorld(Vector *worldPosition, const Vector &localPosition) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr + 12, &localPosition, 12);
        uint32_t a[2] = {gs.addr, gs.addr + 12};
        VCallU32(m_g, 57, a, 2);
        if (worldPosition) memcpy(worldPosition, M + gs.addr, 12);
    }
    void WorldToLocal(Vector *localPosition, const Vector &worldPosition) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr + 12, &worldPosition, 12);
        uint32_t a[2] = {gs.addr, gs.addr + 12};
        VCallU32(m_g, 58, a, 2);
        if (localPosition) memcpy(localPosition, M + gs.addr, 12);
    }
    void LocalToWorldVector(Vector *worldVector, const Vector &localVector) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr + 12, &localVector, 12);
        uint32_t a[2] = {gs.addr, gs.addr + 12};
        VCallU32(m_g, 59, a, 2);
        if (worldVector) memcpy(worldVector, M + gs.addr, 12);
    }
    void WorldToLocalVector(Vector *localVector, const Vector &worldVector) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr + 12, &worldVector, 12);
        uint32_t a[2] = {gs.addr, gs.addr + 12};
        VCallU32(m_g, 60, a, 2);
        if (localVector) memcpy(localVector, M + gs.addr, 12);
    }
    void ApplyForceCenter(const Vector &forceVector) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); memcpy(M + gs.addr, &forceVector, 12);
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 61, a, 1);
    }
    void ApplyForceOffset(const Vector &forceVector, const Vector &worldPosition) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &forceVector, 12);
        memcpy(M + gs.addr + 12, &worldPosition, 12);
        uint32_t a[2] = {gs.addr, gs.addr + 12}; VCallU32(m_g, 62, a, 2);
    }
    void ApplyTorqueCenter(const AngularImpulse &torque) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); memcpy(M + gs.addr, &torque, 12);
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 63, a, 1);
    }
    void CalculateForceOffset(const Vector &forceVector, const Vector &worldPosition, Vector *centerForce, AngularImpulse *centerTorque) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(48);
        memcpy(M + gs.addr, &forceVector, 12);
        memcpy(M + gs.addr + 12, &worldPosition, 12);
        uint32_t a[4] = {gs.addr, gs.addr + 12, centerForce ? gs.addr + 24 : 0u, centerTorque ? gs.addr + 36 : 0u};
        VCallU32(m_g, 64, a, 4);
        if (centerForce) memcpy(centerForce, M + gs.addr + 24, 12);
        if (centerTorque) memcpy(centerTorque, M + gs.addr + 36, 12);
    }
    void CalculateVelocityOffset(const Vector &forceVector, const Vector &worldPosition, Vector *centerVelocity, AngularImpulse *centerAngularVelocity) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(48);
        memcpy(M + gs.addr, &forceVector, 12);
        memcpy(M + gs.addr + 12, &worldPosition, 12);
        uint32_t a[4] = {gs.addr, gs.addr + 12, centerVelocity ? gs.addr + 24 : 0u, centerAngularVelocity ? gs.addr + 36 : 0u};
        VCallU32(m_g, 65, a, 4);
        if (centerVelocity) memcpy(centerVelocity, M + gs.addr + 24, 12);
        if (centerAngularVelocity) memcpy(centerAngularVelocity, M + gs.addr + 36, 12);
    }
    float CalculateLinearDrag(const Vector &unitDirection) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); memcpy(M + gs.addr, &unitDirection, 12);
        uint32_t a[1] = {gs.addr}; return VCallF32(m_g, 66, a, 1);
    }
    float CalculateAngularDrag(const Vector &objectSpaceRotationAxis) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); memcpy(M + gs.addr, &objectSpaceRotationAxis, 12);
        uint32_t a[1] = {gs.addr}; return VCallF32(m_g, 67, a, 1);
    }
    bool GetContactPoint(Vector *contactPoint, IPhysicsObject **contactObject) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(16);
        W32(gs.addr + 12, 0);
        uint32_t a[2] = {contactPoint ? gs.addr : 0u, contactObject ? gs.addr + 12 : 0u};
        bool hit = (VCallU32(m_g, 68, a, 2) & 0xffu) != 0;
        if (hit && contactPoint) memcpy(contactPoint, M + gs.addr, 12);
        if (contactObject) *contactObject = hit ? WrapObject(R32(gs.addr + 12)) : nullptr;
        return hit;
    }
    void SetShadow(float maxSpeed, float maxAngularSpeed, bool allowPhysicsMovement, bool allowPhysicsRotation) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[4] = {FloatBits(maxSpeed), FloatBits(maxAngularSpeed), allowPhysicsMovement ? 1u : 0u, allowPhysicsRotation ? 1u : 0u};
        VCallU32(m_g, 69, a, 4);
    }
    void UpdateShadow(const Vector &targetPosition, const QAngle &targetAngles, bool tempDisableGravity, float timeOffset) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &targetPosition, 12);
        memcpy(M + gs.addr + 12, &targetAngles, 12);
        uint32_t a[4] = {gs.addr, gs.addr + 12, tempDisableGravity ? 1u : 0u, FloatBits(timeOffset)};
        VCallU32(m_g, 70, a, 4);
    }
    int GetShadowPosition(Vector *position, QAngle *angles) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        uint32_t a[2] = {position ? gs.addr : 0u, angles ? gs.addr + 12 : 0u};
        int r = static_cast<int>(VCallU32(m_g, 71, a, 2));
        if (position) memcpy(position, M + gs.addr, 12);
        if (angles) memcpy(angles, M + gs.addr + 12, 12);
        return r;
    }
    IPhysicsShadowController *GetShadowController() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return WrapShadowController(VCallU32(m_g, 72));
    }
    void RemoveShadowController() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gsc = VCallU32(m_g, 72);
        VCallU32(m_g, 73);
        if (gsc) DropShadowControllerWrapper(gsc);
    }
    float ComputeShadowControl(const hlshadowcontrol_params_t &params, float secondsToArrival, float dt) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(hlshadowcontrol_params_t));
        memcpy(M + gs.addr, &params, sizeof(params));
        uint32_t a[3] = {gs.addr, FloatBits(secondsToArrival), FloatBits(dt)};
        return VCallF32(m_g, 74, a, 3);
    }
    const CPhysCollide *GetCollide() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return GuestToHostOpaque<CPhysCollide>(VCallU32(m_g, 75));
    }
    const char *GetName() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gp = VCallU32(m_g, 76);
        return gp ? reinterpret_cast<const char *>(M + gp) : "";
    }
    void BecomeTrigger() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 77); }
    void RemoveTrigger() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 78); }
    void BecomeHinged(int localAxis) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {static_cast<uint32_t>(localAxis)}; VCallU32(m_g, 79, a, 1); }
    void RemoveHinged() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 80); }
    IPhysicsFrictionSnapshot *CreateFrictionSnapshot() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return WrapFrictionSnapshot(VCallU32(m_g, 81));
    }
    void DestroyFrictionSnapshot(IPhysicsFrictionSnapshot *pSnapshot) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pSnapshot) return;
        uint32_t gs = UnwrapFrictionSnapshot(pSnapshot);
        uint32_t a[1] = {gs};
        VCallU32(m_g, 82, a, 1);
        DropFrictionSnapshotWrapper(gs);
    }
    void OutputDebugInfo() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 83); }
    // Slots 84..89 (OBJECT_WELDING == 0)
    void SetUseAlternateGravity(bool bSet) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {bSet ? 1u : 0u}; VCallU32(m_g, 84, a, 1); }
    void SetCollisionHints(uint32 collisionHints) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {collisionHints}; VCallU32(m_g, 85, a, 1); }
    uint32 GetCollisionHints() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallU32(m_g, 86); }
    IPhysics2Actor *GetPhysics2Actor() override { return nullptr; }
    void SetCollisionRulesCache(const PhysicsCollisionRulesCache_t &cache, bool bForce) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gc(sizeof(PhysicsCollisionRulesCache_t));
        memcpy(M + gc.addr, &cache, sizeof(cache));
        uint32_t a[2] = {gc.addr, bForce ? 1u : 0u};
        VCallU32(m_g, 88, a, 2);
    }
    const PhysicsCollisionRulesCache_t &GetCollisionRulesCache() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gp = VCallU32(m_g, 89);
        static const PhysicsCollisionRulesCache_t s_empty{};
        return gp ? *reinterpret_cast<const PhysicsCollisionRulesCache_t *>(M + gp) : s_empty;
    }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

class CHavokConstraint final : public IPhysicsConstraint {
public:
    explicit CHavokConstraint(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    void Activate() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 2); }
    void Deactivate() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 3); }
    void SetGameData(void *gameData) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {PtrToToken(gameData)}; VCallU32(m_g, 4, a, 1); }
    void *GetGameData() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return TokenToPtr(VCallU32(m_g, 5)); }
    IPhysicsObject *GetReferenceObject() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return WrapObject(VCallU32(m_g, 6)); }
    IPhysicsObject *GetAttachedObject() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return WrapObject(VCallU32(m_g, 7)); }
    void SetLinearMotor(float speed, float maxLinearImpulse) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[2] = {FloatBits(speed), FloatBits(maxLinearImpulse)}; VCallU32(m_g, 8, a, 2); }
    void SetAngularMotor(float rotSpeed, float maxAngularImpulse) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[2] = {FloatBits(rotSpeed), FloatBits(maxAngularImpulse)}; VCallU32(m_g, 9, a, 2); }
    void UpdateRagdollTransforms(const matrix3x4_t &constraintToReference, const matrix3x4_t &constraintToAttached) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(2 * sizeof(matrix3x4_t));
        memcpy(M + gs.addr, &constraintToReference, sizeof(matrix3x4_t));
        memcpy(M + gs.addr + sizeof(matrix3x4_t), &constraintToAttached, sizeof(matrix3x4_t));
        uint32_t a[2] = {gs.addr, gs.addr + static_cast<uint32_t>(sizeof(matrix3x4_t))};
        VCallU32(m_g, 10, a, 2);
    }
    bool GetConstraintTransform(matrix3x4_t *pConstraintToReference, matrix3x4_t *pConstraintToAttached) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(2 * sizeof(matrix3x4_t));
        uint32_t a[2] = {pConstraintToReference ? gs.addr : 0u, pConstraintToAttached ? gs.addr + static_cast<uint32_t>(sizeof(matrix3x4_t)) : 0u};
        bool ok = (VCallU32(m_g, 11, a, 2) & 0xffu) != 0;
        if (ok && pConstraintToReference) memcpy(pConstraintToReference, M + gs.addr, sizeof(matrix3x4_t));
        if (ok && pConstraintToAttached) memcpy(pConstraintToAttached, M + gs.addr + sizeof(matrix3x4_t), sizeof(matrix3x4_t));
        return ok;
    }
    bool GetConstraintParams(constraint_breakableparams_t *pParams) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(constraint_breakableparams_t));
        uint32_t a[1] = {gs.addr};
        bool ok = (VCallU32(m_g, 12, a, 1) & 0xffu) != 0;
        if (ok && pParams) memcpy(pParams, M + gs.addr, sizeof(*pParams));
        return ok;
    }
    void OutputDebugInfo() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 13); }
    IPhysics2Constraint *GetPhysics2Constraint() override { return nullptr; }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

class CHavokConstraintGroup final : public IPhysicsConstraintGroup {
public:
    explicit CHavokConstraintGroup(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    void Activate() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 2); }
    bool IsInErrorState() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 3) & 0xffu) != 0; }
    void ClearErrorState() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 4); }
    void GetErrorParams(constraint_groupparams_t *pParams) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(constraint_groupparams_t));
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 5, a, 1);
        if (pParams) memcpy(pParams, M + gs.addr, sizeof(*pParams));
    }
    void SetErrorParams(const constraint_groupparams_t &params) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(constraint_groupparams_t));
        memcpy(M + gs.addr, &params, sizeof(params));
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 6, a, 1);
    }
    void SolvePenetration(IPhysicsObject *pObj0, IPhysicsObject *pObj1) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {UnwrapObject(pObj0), UnwrapObject(pObj1)}; VCallU32(m_g, 7, a, 2);
    }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

class CHavokSpring final : public IPhysicsSpring {
public:
    explicit CHavokSpring(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    void GetEndpoints(Vector *worldPositionStart, Vector *worldPositionEnd) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        uint32_t a[2] = {worldPositionStart ? gs.addr : 0u, worldPositionEnd ? gs.addr + 12 : 0u};
        VCallU32(m_g, 2, a, 2);
        if (worldPositionStart) memcpy(worldPositionStart, M + gs.addr, 12);
        if (worldPositionEnd) memcpy(worldPositionEnd, M + gs.addr + 12, 12);
    }
    void SetSpringConstant(float v) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(v)}; VCallU32(m_g, 3, a, 1); }
    void SetSpringDamping(float v) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(v)}; VCallU32(m_g, 4, a, 1); }
    void SetSpringLength(float v) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(v)}; VCallU32(m_g, 5, a, 1); }
    IPhysicsObject *GetStartObject() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return WrapObject(VCallU32(m_g, 6)); }
    IPhysicsObject *GetEndObject() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return WrapObject(VCallU32(m_g, 7)); }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

class CHavokFluidController final : public IPhysicsFluidController {
public:
    explicit CHavokFluidController(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    void SetGameData(void *pGameData) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {PtrToToken(pGameData)}; VCallU32(m_g, 2, a, 1); }
    void *GetGameData() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return TokenToPtr(VCallU32(m_g, 3)); }
    void GetSurfacePlane(Vector *pNormal, float *pDist) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(16);
        uint32_t a[2] = {pNormal ? gs.addr : 0u, pDist ? gs.addr + 12 : 0u};
        VCallU32(m_g, 4, a, 2);
        if (pNormal) memcpy(pNormal, M + gs.addr, 12);
        if (pDist) memcpy(pDist, M + gs.addr + 12, 4);
    }
    float GetDensity() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 5); }
    void WakeAllSleepingObjects() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 6); }
    int GetContents() const override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return static_cast<int>(VCallU32(m_g, 7)); }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

class CHavokFrictionSnapshot final : public IPhysicsFrictionSnapshot {
public:
    explicit CHavokFrictionSnapshot(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    bool IsValid() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 2) & 0xffu) != 0; }
    IPhysicsObject *GetObject(int index) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {static_cast<uint32_t>(index)}; return WrapObject(VCallU32(m_g, 3, a, 1)); }
    int GetMaterial(int index) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {static_cast<uint32_t>(index)}; return static_cast<int>(VCallU32(m_g, 4, a, 1)); }
    void GetContactPoint(Vector &out) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); GuestScratch gs(12); uint32_t a[1] = {gs.addr}; VCallU32(m_g, 5, a, 1); memcpy(&out, M + gs.addr, 12); }
    void GetSurfaceNormal(Vector &out) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); GuestScratch gs(12); uint32_t a[1] = {gs.addr}; VCallU32(m_g, 6, a, 1); memcpy(&out, M + gs.addr, 12); }
    float GetNormalForce() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 7); }
    float GetEnergyAbsorbed() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 8); }
    void RecomputeFriction() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 9); }
    void ClearFrictionForce() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 10); }
    void MarkContactForDelete() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 11); }
    void DeleteAllMarkedContacts(bool wakeObjects) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {wakeObjects ? 1u : 0u}; VCallU32(m_g, 12, a, 1); }
    void NextFrictionData() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 13); }
    float GetFrictionCoefficient() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 14); }
    void GetFrictionData(frictiondata_t &data) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(frictiondata_t));
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 15, a, 1);
        memcpy(&data, M + gs.addr, sizeof(data));
    }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

class CHavokMotionController final : public IPhysicsMotionController {
public:
    explicit CHavokMotionController(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    void SetEventHandler(IMotionEvent *handler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {ProxyMotionEvent(handler)}; VCallU32(m_g, 2, a, 1);
    }
    void AttachObject(IPhysicsObject *pObject, bool checkIfAlreadyAttached) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {UnwrapObject(pObject), checkIfAlreadyAttached ? 1u : 0u}; VCallU32(m_g, 3, a, 2);
    }
    void DetachObject(IPhysicsObject *pObject) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {UnwrapObject(pObject)}; VCallU32(m_g, 4, a, 1);
    }
    int CountObjects() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return static_cast<int>(VCallU32(m_g, 5)); }
    void GetObjects(IPhysicsObject **pObjectList) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        int cnt = CountObjects();
        if (cnt <= 0 || !pObjectList) return;
        GuestScratch gs(static_cast<uint32_t>(cnt * 4));
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 6, a, 1);
        for (int i = 0; i < cnt; ++i) pObjectList[i] = WrapObject(R32(gs.addr + static_cast<uint32_t>(i * 4)));
    }
    void ClearObjects() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 7); }
    void WakeObjects() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 8); }
    void SetPriority(priority_t priority) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {static_cast<uint32_t>(priority)};
        VCallU32(m_g, 9, a, 1);
    }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

class CHavokShadowController final : public IPhysicsShadowController {
public:
    explicit CHavokShadowController(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    void Update(const Vector &position, const QAngle &angles, float timeOffset) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &position, 12); memcpy(M + gs.addr + 12, &angles, 12);
        uint32_t a[3] = {gs.addr, gs.addr + 12, FloatBits(timeOffset)}; VCallU32(m_g, 2, a, 3);
    }
    void MaxSpeed(float maxSpeed, float maxAngularSpeed) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[2] = {FloatBits(maxSpeed), FloatBits(maxAngularSpeed)}; VCallU32(m_g, 3, a, 2); }
    void StepUp(float height) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(height)}; VCallU32(m_g, 4, a, 1); }
    void SetTeleportDistance(float teleportDistance) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(teleportDistance)}; VCallU32(m_g, 5, a, 1); }
    bool AllowsTranslation() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 6) & 0xffu) != 0; }
    bool AllowsRotation() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 7) & 0xffu) != 0; }
    void SetPhysicallyControlled(bool isPhysicallyControlled) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {isPhysicallyControlled ? 1u : 0u}; VCallU32(m_g, 8, a, 1); }
    bool IsPhysicallyControlled() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 9) & 0xffu) != 0; }
    void GetLastImpulse(Vector *pOut) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); uint32_t a[1] = {gs.addr}; VCallU32(m_g, 10, a, 1);
        if (pOut) memcpy(pOut, M + gs.addr, 12);
    }
    void UseShadowMaterial(bool bUseShadowMaterial) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {bUseShadowMaterial ? 1u : 0u}; VCallU32(m_g, 11, a, 1); }
    void ObjectMaterialChanged(int materialIndex) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {static_cast<uint32_t>(materialIndex)}; VCallU32(m_g, 12, a, 1); }
    float GetTargetPosition(Vector *pPositionOut, QAngle *pAnglesOut) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        uint32_t a[2] = {pPositionOut ? gs.addr : 0u, pAnglesOut ? gs.addr + 12 : 0u};
        float r = VCallF32(m_g, 13, a, 2);
        if (pPositionOut) memcpy(pPositionOut, M + gs.addr, 12);
        if (pAnglesOut) memcpy(pAnglesOut, M + gs.addr + 12, 12);
        return r;
    }
    float GetTeleportDistance() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 14); }
    void GetMaxSpeed(float *pMaxSpeedOut, float *pMaxAngularSpeedOut) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(8);
        uint32_t a[2] = {pMaxSpeedOut ? gs.addr : 0u, pMaxAngularSpeedOut ? gs.addr + 4 : 0u};
        VCallU32(m_g, 15, a, 2);
        if (pMaxSpeedOut) memcpy(pMaxSpeedOut, M + gs.addr, 4);
        if (pMaxAngularSpeedOut) memcpy(pMaxAngularSpeedOut, M + gs.addr + 4, 4);
    }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

class CHavokPlayerController final : public IPhysicsPlayerController {
public:
    explicit CHavokPlayerController(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
    void Update(const Vector &position, const Vector &velocity, float secondsToArrival, bool onground, IPhysicsObject *ground) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &position, 12); memcpy(M + gs.addr + 12, &velocity, 12);
        uint32_t a[5] = {gs.addr, gs.addr + 12, FloatBits(secondsToArrival), onground ? 1u : 0u, UnwrapObject(ground)};
        VCallU32(m_g, 2, a, 5);
    }
    void SetEventHandler(IPhysicsPlayerControllerEvent *handler) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {ProxyPlayerControllerEvent(handler)}; VCallU32(m_g, 3, a, 1); }
    bool IsInContact() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 4) & 0xffu) != 0; }
    void MaxSpeed(const Vector &maxVelocity) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); GuestScratch gs(12); memcpy(M + gs.addr, &maxVelocity, 12); uint32_t a[1] = {gs.addr}; VCallU32(m_g, 5, a, 1); }
    void SetObject(IPhysicsObject *pObject) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {UnwrapObject(pObject)};
        VCallU32(m_g, 6, a, 1);
        m_objectDeleted = (pObject == nullptr);
    }
    int GetShadowPosition(Vector *position, QAngle *angles) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        uint32_t a[2] = {position ? gs.addr : 0u, angles ? gs.addr + 12 : 0u};
        int r = static_cast<int>(VCallU32(m_g, 7, a, 2));
        if (position) memcpy(position, M + gs.addr, 12);
        if (angles) memcpy(angles, M + gs.addr + 12, 12);
        return r;
    }
    void StepUp(float height) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(height)}; VCallU32(m_g, 8, a, 1); }
    void Jump() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 9); }
    void GetShadowVelocity(Vector *velocity) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); uint32_t a[1] = {gs.addr}; VCallU32(m_g, 10, a, 1);
        if (velocity) memcpy(velocity, M + gs.addr, 12);
    }
    IPhysicsObject *GetObject() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (m_objectDeleted) return nullptr;
        return WrapObject(VCallU32(m_g, 11));
    }
    void NotifyObjectDeleted(uint32_t deadGuestObj) {
        if (!m_objectDeleted && deadGuestObj && VCallU32(m_g, 11) == deadGuestObj) {
            m_objectDeleted = true;
        }
    }
    void GetLastImpulse(Vector *pOut) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12); uint32_t a[1] = {gs.addr}; VCallU32(m_g, 12, a, 1);
        if (pOut) memcpy(pOut, M + gs.addr, 12);
    }
    void SetPushMassLimit(float maxPushMass) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(maxPushMass)}; VCallU32(m_g, 13, a, 1); }
    void SetPushSpeedLimit(float maxPushSpeed) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(maxPushSpeed)}; VCallU32(m_g, 14, a, 1); }
    float GetPushMassLimit() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 15); }
    float GetPushSpeedLimit() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return VCallF32(m_g, 16); }
    bool WasFrozen() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 17) & 0xffu) != 0; }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
    bool m_objectDeleted = false;
};

class CHavokVehicleController final : public IPhysicsVehicleController {
public:
    explicit CHavokVehicleController(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }
    uint32_t OwnerEnv() const { return m_ownerEnv; }
    void SetOwnerEnv(uint32_t env) { if (env) m_ownerEnv = env; }
    void Update(float dt, vehicle_controlparams_t &controls) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(vehicle_controlparams_t));
        memcpy(M + gs.addr, &controls, sizeof(controls));
        uint32_t a[2] = {FloatBits(dt), gs.addr};
        VCallU32(m_g, 2, a, 2);
        memcpy(&controls, M + gs.addr, sizeof(controls));
    }
    const vehicle_operatingparams_t &GetOperatingParams() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gp = VCallU32(m_g, 3);
        static const vehicle_operatingparams_t s_empty{};
        return gp ? *reinterpret_cast<const vehicle_operatingparams_t *>(M + gp) : s_empty;
    }
    const vehicleparams_t &GetVehicleParams() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gp = VCallU32(m_g, 4);
        static const vehicleparams_t s_empty{};
        return gp ? *reinterpret_cast<const vehicleparams_t *>(M + gp) : s_empty;
    }
    vehicleparams_t &GetVehicleParamsForChange() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gp = VCallU32(m_g, 5);
        static vehicleparams_t s_empty{};
        return gp ? *reinterpret_cast<vehicleparams_t *>(M + gp) : s_empty;
    }
    float UpdateBooster(float dt) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {FloatBits(dt)}; return VCallF32(m_g, 6, a, 1); }
    int GetWheelCount() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return static_cast<int>(VCallU32(m_g, 7)); }
    IPhysicsObject *GetWheel(int index) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {static_cast<uint32_t>(index)}; return WrapNewObject(VCallU32(m_g, 8, a, 1), m_ownerEnv); }
    bool GetWheelContactPoint(int index, Vector *pContactPoint, int *pSurfaceProps) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(16);
        uint32_t a[3] = {static_cast<uint32_t>(index), pContactPoint ? gs.addr : 0u, pSurfaceProps ? gs.addr + 12 : 0u};
        bool hit = (VCallU32(m_g, 9, a, 3) & 0xffu) != 0;
        if (pContactPoint) memcpy(pContactPoint, M + gs.addr, 12);
        if (pSurfaceProps) *pSurfaceProps = static_cast<int>(R32(gs.addr + 12));
        return hit;
    }
    void SetSpringLength(int wheelIndex, float length) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[2] = {static_cast<uint32_t>(wheelIndex), FloatBits(length)}; VCallU32(m_g, 10, a, 2); }
    void SetWheelFriction(int wheelIndex, float friction) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[2] = {static_cast<uint32_t>(wheelIndex), FloatBits(friction)}; VCallU32(m_g, 11, a, 2); }
    void OnVehicleEnter() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 12); }
    void OnVehicleExit() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 13); }
    void SetEngineDisabled(bool bDisable) override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); uint32_t a[1] = {bDisable ? 1u : 0u}; VCallU32(m_g, 14, a, 1); }
    bool IsEngineDisabled() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); return (VCallU32(m_g, 15) & 0xffu) != 0; }
    void GetCarSystemDebugData(vehicle_debugcarsystem_t &debugCarSystem) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(vehicle_debugcarsystem_t));
        uint32_t a[1] = {gs.addr}; VCallU32(m_g, 16, a, 1);
        memcpy(&debugCarSystem, M + gs.addr, sizeof(debugCarSystem));
    }
    void VehicleDataReload() override { std::lock_guard<std::recursive_mutex> lk(g_havokMutex); VCallU32(m_g, 17); }
private:
    uint32_t m_g;
    uint32_t m_ownerEnv = 0;
};

template <typename Wrapper, typename Iface>
struct WrapperTable {
    std::unordered_map<uint32_t, Wrapper *> byGuest;
    std::unordered_set<const Wrapper *> liveHosts;
    std::vector<Wrapper *> retiredHosts;

    Iface *Wrap(uint32_t g, uint32_t ownerEnv = 0) {
        if (!g) return nullptr;
        auto it = byGuest.find(g);
        if (it != byGuest.end()) {
            if (ownerEnv) it->second->SetOwnerEnv(ownerEnv);
            return it->second;
        }
        auto *w = new Wrapper(g);
        w->SetOwnerEnv(ownerEnv);
        byGuest[g] = w;
        liveHosts.insert(w);
        return w;
    }
    Iface *WrapNew(uint32_t g, uint32_t ownerEnv = 0) {
        if (!g) return nullptr;
        auto it = byGuest.find(g);
        if (it != byGuest.end()) {
            // Guest reused this address before the old host wrapper was dropped.
            // Keep the old wrapper alive in retiredHosts until its own DropExact/DropByEnv.
            retiredHosts.push_back(it->second);
            byGuest.erase(it);
        }
        auto *w = new Wrapper(g);
        w->SetOwnerEnv(ownerEnv);
        byGuest[g] = w;
        liveHosts.insert(w);
        return w;
    }
    uint32_t Unwrap(const Iface *h) {
        return h ? static_cast<const Wrapper *>(h)->Guest() : 0;
    }
    bool IsLive(const Iface *h) const {
        return h && liveHosts.find(static_cast<const Wrapper *>(h)) != liveHosts.end();
    }
    void DropExact(uint32_t g, const Iface *h) {
        if (!h) return;
        Wrapper *w = const_cast<Wrapper *>(static_cast<const Wrapper *>(h));
        if (liveHosts.erase(w) == 0) return;
        if (g) {
            auto it = byGuest.find(g);
            if (it != byGuest.end() && it->second == w) {
                byGuest.erase(it);
            }
        }
        auto rit = std::find(retiredHosts.begin(), retiredHosts.end(), w);
        if (rit != retiredHosts.end()) {
            *rit = retiredHosts.back();
            retiredHosts.pop_back();
        }
        delete w;
    }
    void Drop(uint32_t g) {
        auto it = byGuest.find(g);
        if (it != byGuest.end()) {
            DropExact(g, it->second);
        }
    }
    void DropByEnv(uint32_t env) {
        for (auto it = byGuest.begin(); it != byGuest.end(); ) {
            if (it->second->OwnerEnv() == env) {
                Wrapper *w = it->second;
                liveHosts.erase(w);
                delete w;
                it = byGuest.erase(it);
            } else {
                ++it;
            }
        }
        for (size_t i = 0; i < retiredHosts.size(); ) {
            Wrapper *w = retiredHosts[i];
            if (w->OwnerEnv() == env) {
                liveHosts.erase(w);
                delete w;
                retiredHosts[i] = retiredHosts.back();
                retiredHosts.pop_back();
            } else {
                ++i;
            }
        }
    }
};

static WrapperTable<CHavokPhysicsObject, IPhysicsObject> g_objTab;
static WrapperTable<CHavokConstraint, IPhysicsConstraint> g_cstTab;
static WrapperTable<CHavokConstraintGroup, IPhysicsConstraintGroup> g_grpTab;
static WrapperTable<CHavokSpring, IPhysicsSpring> g_sprTab;
static WrapperTable<CHavokFluidController, IPhysicsFluidController> g_fldTab;
static WrapperTable<CHavokFrictionSnapshot, IPhysicsFrictionSnapshot> g_frcTab;
static WrapperTable<CHavokMotionController, IPhysicsMotionController> g_motTab;
static WrapperTable<CHavokShadowController, IPhysicsShadowController> g_shdTab;
static WrapperTable<CHavokPlayerController, IPhysicsPlayerController> g_plrTab;
static WrapperTable<CHavokVehicleController, IPhysicsVehicleController> g_vehTab;

} // namespace

IPhysicsObject *WrapObject(uint32_t g, uint32_t ownerEnv) { return g_objTab.Wrap(g, ownerEnv); }
IPhysicsObject *WrapNewObject(uint32_t g, uint32_t ownerEnv) { return g_objTab.WrapNew(g, ownerEnv); }
uint32_t UnwrapObject(const IPhysicsObject *h) { return g_objTab.Unwrap(h); }
bool IsLiveObjectWrapper(const IPhysicsObject *h) { return g_objTab.IsLive(h); }
void DropObjectWrapperExact(uint32_t g, IPhysicsObject *h) {
    if (!g_objTab.IsLive(h)) return;
    if (g) {
        auto it = g_objTab.byGuest.find(g);
        if (it != g_objTab.byGuest.end() && it->second == h) {
            uint32_t ownerEnv = it->second->OwnerEnv();
            for (auto &kv : g_plrTab.byGuest) {
                if (!ownerEnv || !kv.second->OwnerEnv() || kv.second->OwnerEnv() == ownerEnv) {
                    kv.second->NotifyObjectDeleted(g);
                }
            }
        }
    }
    g_objTab.DropExact(g, h);
}
void DropObjectWrapper(uint32_t g) {
    if (!g) return;
    auto it = g_objTab.byGuest.find(g);
    if (it != g_objTab.byGuest.end()) {
        DropObjectWrapperExact(g, it->second);
    }
}

void PurgeEnvironmentWrappers(uint32_t guestEnv) {
    if (!guestEnv) return;
    g_plrTab.DropByEnv(guestEnv);
    g_vehTab.DropByEnv(guestEnv);
    g_shdTab.DropByEnv(guestEnv);
    g_motTab.DropByEnv(guestEnv);
    g_frcTab.DropByEnv(guestEnv);
    g_fldTab.DropByEnv(guestEnv);
    g_sprTab.DropByEnv(guestEnv);
    g_grpTab.DropByEnv(guestEnv);
    g_cstTab.DropByEnv(guestEnv);
    g_objTab.DropByEnv(guestEnv);
}

IPhysicsConstraint *WrapConstraint(uint32_t g, uint32_t ownerEnv) { return g_cstTab.Wrap(g, ownerEnv); }
uint32_t UnwrapConstraint(const IPhysicsConstraint *h) { return g_cstTab.Unwrap(h); }
void DropConstraintWrapper(uint32_t g) { g_cstTab.Drop(g); }

IPhysicsConstraintGroup *WrapConstraintGroup(uint32_t g, uint32_t ownerEnv) { return g_grpTab.Wrap(g, ownerEnv); }
uint32_t UnwrapConstraintGroup(const IPhysicsConstraintGroup *h) { return g_grpTab.Unwrap(h); }
void DropConstraintGroupWrapper(uint32_t g) { g_grpTab.Drop(g); }

IPhysicsSpring *WrapSpring(uint32_t g, uint32_t ownerEnv) { return g_sprTab.Wrap(g, ownerEnv); }
uint32_t UnwrapSpring(const IPhysicsSpring *h) { return g_sprTab.Unwrap(h); }
void DropSpringWrapper(uint32_t g) { g_sprTab.Drop(g); }

IPhysicsFluidController *WrapFluidController(uint32_t g, uint32_t ownerEnv) { return g_fldTab.Wrap(g, ownerEnv); }
uint32_t UnwrapFluidController(const IPhysicsFluidController *h) { return g_fldTab.Unwrap(h); }
void DropFluidControllerWrapper(uint32_t g) { g_fldTab.Drop(g); }

IPhysicsFrictionSnapshot *WrapFrictionSnapshot(uint32_t g, uint32_t ownerEnv) { return g_frcTab.Wrap(g, ownerEnv); }
uint32_t UnwrapFrictionSnapshot(const IPhysicsFrictionSnapshot *h) { return g_frcTab.Unwrap(h); }
void DropFrictionSnapshotWrapper(uint32_t g) { g_frcTab.Drop(g); }

IPhysicsMotionController *WrapMotionController(uint32_t g, uint32_t ownerEnv) { return g_motTab.Wrap(g, ownerEnv); }
uint32_t UnwrapMotionController(const IPhysicsMotionController *h) { return g_motTab.Unwrap(h); }
void DropMotionControllerWrapper(uint32_t g) { g_motTab.Drop(g); }

IPhysicsShadowController *WrapShadowController(uint32_t g, uint32_t ownerEnv) { return g_shdTab.Wrap(g, ownerEnv); }
uint32_t UnwrapShadowController(const IPhysicsShadowController *h) { return g_shdTab.Unwrap(h); }
void DropShadowControllerWrapper(uint32_t g) { g_shdTab.Drop(g); }

IPhysicsPlayerController *WrapPlayerController(uint32_t g, uint32_t ownerEnv) { return g_plrTab.Wrap(g, ownerEnv); }
uint32_t UnwrapPlayerController(const IPhysicsPlayerController *h) { return g_plrTab.Unwrap(h); }
void DropPlayerControllerWrapper(uint32_t g) { g_plrTab.Drop(g); }

IPhysicsVehicleController *WrapVehicleController(uint32_t g, uint32_t ownerEnv) { return g_vehTab.Wrap(g, ownerEnv); }
uint32_t UnwrapVehicleController(const IPhysicsVehicleController *h) { return g_vehTab.Unwrap(h); }
void DropVehicleControllerWrapper(uint32_t g) { g_vehTab.Drop(g); }

} // namespace havok_bridge
