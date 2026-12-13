#include "havok_vm.h"

namespace havok_bridge {

namespace {

class CHavokPhysics final : public IPhysics {
public:
    uint32_t Guest() {
        if (!m_g) m_g = GuestCreateInterface(VPHYSICS_INTERFACE_VERSION);
        return m_g;
    }

    // IAppSystem (slots 0..4)
    bool Connect(CreateInterfaceFn) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {rt_dynamic_import("havok_cb_appfactory")};
        return (VCallU32(Guest(), 0, a, 1) & 0xffu) != 0;
    }
    void Disconnect() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        VCallU32(Guest(), 1);
    }
    void *QueryInterface(const char *pInterfaceName) override {
        if (!pInterfaceName) return nullptr;
        if (strcmp(pInterfaceName, VPHYSICS_INTERFACE_VERSION) == 0) return static_cast<IPhysics *>(this);
        if (strcmp(pInterfaceName, VPHYSICS_COLLISION_INTERFACE_VERSION) == 0) return GetCollisionSingleton();
        if (strcmp(pInterfaceName, VPHYSICS_SURFACEPROPS_INTERFACE_VERSION) == 0) return GetSurfacePropsSingleton();
        return nullptr;
    }
    InitReturnVal_t Init() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return static_cast<InitReturnVal_t>(VCallU32(Guest(), 3));
    }
    void Shutdown() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        VCallU32(Guest(), 4);
        PurgeGuestBridgeState();
    }

    // IPhysics (slots 5..12)
    IPhysicsEnvironment *CreateEnvironment() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return WrapEnvironment(VCallU32(Guest(), 5));
    }
    void DestroyEnvironment(IPhysicsEnvironment *pEnvironment) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pEnvironment) return;
        uint32_t ge = UnwrapEnvironment(pEnvironment);
        uint32_t a[1] = {ge};
        VCallU32(Guest(), 6, a, 1);
        PurgeEnvironmentWrappers(ge);
        DropEnvironmentWrapper(ge);
    }
    IPhysicsEnvironment *GetActiveEnvironmentByIndex(int index) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {static_cast<uint32_t>(index)};
        return WrapEnvironment(VCallU32(Guest(), 7, a, 1));
    }
    IPhysicsObjectPairHash *CreateObjectPairHash() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return WrapObjectPairHash(VCallU32(Guest(), 8));
    }
    void DestroyObjectPairHash(IPhysicsObjectPairHash *pHash) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pHash) return;
        uint32_t gh = UnwrapObjectPairHash(pHash);
        uint32_t a[1] = {gh};
        VCallU32(Guest(), 9, a, 1);
        DropObjectPairHashWrapper(gh);
    }
    IPhysicsCollisionSet *FindOrCreateCollisionSet(unsigned int id, int maxElementCount) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {id, static_cast<uint32_t>(maxElementCount)};
        return WrapCollisionSet(VCallU32(Guest(), 10, a, 2));
    }
    IPhysicsCollisionSet *FindCollisionSet(unsigned int id) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {id};
        return WrapCollisionSet(VCallU32(Guest(), 11, a, 1));
    }
    void DestroyAllCollisionSets() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        VCallU32(Guest(), 12);
        DropAllCollisionSetWrappers();
    }

private:
    uint32_t m_g = 0;
};

static CHavokPhysics g_physicsSingleton;

} // namespace

IPhysics *GetPhysicsSingleton() { return &g_physicsSingleton; }

} // namespace havok_bridge

extern "C" __attribute__((visibility("default")))
void *CreateInterface(const char *pName, int *pReturnCode) {
    if (pName) {
        if (!havok_bridge::EnsureGuestInitialized()) {
            if (pReturnCode) *pReturnCode = IFACE_FAILED;
            return nullptr;
        }
        void *res = nullptr;
        if (strcmp(pName, VPHYSICS_INTERFACE_VERSION) == 0) {
            res = static_cast<IPhysics *>(havok_bridge::GetPhysicsSingleton());
        } else if (strcmp(pName, VPHYSICS_COLLISION_INTERFACE_VERSION) == 0) {
            res = static_cast<IPhysicsCollision *>(havok_bridge::GetCollisionSingleton());
        } else if (strcmp(pName, VPHYSICS_SURFACEPROPS_INTERFACE_VERSION) == 0) {
            res = static_cast<IPhysicsSurfaceProps *>(havok_bridge::GetSurfacePropsSingleton());
        }
        if (res) {
            if (pReturnCode) *pReturnCode = IFACE_OK;
            return res;
        }
    }
    if (pReturnCode) *pReturnCode = IFACE_FAILED;
    return nullptr;
}
