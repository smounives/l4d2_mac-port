#include "havok_vm.h"

namespace havok_bridge {

namespace {

class CHavokPolyhedron final : public CPolyhedron {
public:
    ~CHavokPolyhedron() override {
        delete[] pVertices;
        delete[] pLines;
        delete[] pIndices;
        delete[] pPolygons;
    }
    void Release() override {
        delete this;
    }
};

static CPolyhedron *CopyGuestPolyhedronToHost(uint32_t gPoly) {
    if (!gPoly) return nullptr;
    auto *hp = new CHavokPolyhedron();
    uint32_t gVerts = R32(gPoly + 4);
    uint32_t gLines = R32(gPoly + 8);
    uint32_t gIdx = R32(gPoly + 12);
    uint32_t gPolys = R32(gPoly + 16);
    hp->iVertexCount = R16(gPoly + 20);
    hp->iLineCount = R16(gPoly + 22);
    hp->iIndexCount = R16(gPoly + 24);
    hp->iPolygonCount = R16(gPoly + 26);

    hp->pVertices = hp->iVertexCount ? new Vector[hp->iVertexCount] : nullptr;
    if (hp->pVertices && gVerts) memcpy(hp->pVertices, M + gVerts, hp->iVertexCount * sizeof(Vector));

    hp->pLines = hp->iLineCount ? new Polyhedron_IndexedLine_t[hp->iLineCount] : nullptr;
    if (hp->pLines && gLines) memcpy(hp->pLines, M + gLines, hp->iLineCount * sizeof(Polyhedron_IndexedLine_t));

    hp->pIndices = hp->iIndexCount ? new Polyhedron_IndexedLineReference_t[hp->iIndexCount] : nullptr;
    if (hp->pIndices && gIdx) memcpy(hp->pIndices, M + gIdx, hp->iIndexCount * sizeof(Polyhedron_IndexedLineReference_t));

    hp->pPolygons = hp->iPolygonCount ? new Polyhedron_IndexedPolygon_t[hp->iPolygonCount] : nullptr;
    if (hp->pPolygons && gPolys) memcpy(hp->pPolygons, M + gPolys, hp->iPolygonCount * sizeof(Polyhedron_IndexedPolygon_t));
    return hp;
}

class CHavokCollisionQuery final : public ICollisionQuery {
public:
    explicit CHavokCollisionQuery(uint32_t g) : m_g(g) {}
    uint32_t Guest() const { return m_g; }

    int ConvexCount() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return static_cast<int>(VCallU32(m_g, 2));
    }
    int TriangleCount(int convexIndex) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {static_cast<uint32_t>(convexIndex)};
        return static_cast<int>(VCallU32(m_g, 3, a, 1));
    }
    unsigned int GetGameData(int convexIndex) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {static_cast<uint32_t>(convexIndex)};
        return VCallU32(m_g, 4, a, 1);
    }
    void GetTriangleVerts(int convexIndex, int triangleIndex, Vector *verts) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gv(3 * sizeof(Vector));
        uint32_t a[3] = {static_cast<uint32_t>(convexIndex), static_cast<uint32_t>(triangleIndex), gv.addr};
        VCallU32(m_g, 5, a, 3);
        if (verts) memcpy(verts, M + gv.addr, 3 * sizeof(Vector));
    }
    void SetTriangleVerts(int convexIndex, int triangleIndex, const Vector *verts) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gv(3 * sizeof(Vector));
        if (verts) memcpy(M + gv.addr, verts, 3 * sizeof(Vector));
        uint32_t a[3] = {static_cast<uint32_t>(convexIndex), static_cast<uint32_t>(triangleIndex), gv.addr};
        VCallU32(m_g, 6, a, 3);
    }
    int GetTriangleMaterialIndex(int convexIndex, int triangleIndex) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {static_cast<uint32_t>(convexIndex), static_cast<uint32_t>(triangleIndex)};
        return static_cast<int>(VCallU32(m_g, 7, a, 2));
    }
    void SetTriangleMaterialIndex(int convexIndex, int triangleIndex, int index7bits) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[3] = {static_cast<uint32_t>(convexIndex), static_cast<uint32_t>(triangleIndex), static_cast<uint32_t>(index7bits)};
        VCallU32(m_g, 8, a, 3);
    }
private:
    uint32_t m_g;
};

class CHavokKeyParser final : public IVPhysicsKeyParser {
public:
    explicit CHavokKeyParser(uint32_t g, uint32_t ownedBuf = 0) : m_g(g), m_ownedKeyBuf(ownedBuf) {}
    ~CHavokKeyParser() override {
        if (m_ownedKeyBuf) {
            GuestFree(m_ownedKeyBuf);
            m_ownedKeyBuf = 0;
        }
    }
    void SetOwnedKeyBuf(uint32_t buf) {
        if (m_ownedKeyBuf && m_ownedKeyBuf != buf) GuestFree(m_ownedKeyBuf);
        m_ownedKeyBuf = buf;
    }
    uint32_t Guest() const { return m_g; }

    const char *GetCurrentBlockName() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gp = VCallU32(m_g, 2);
        return gp ? reinterpret_cast<const char *>(M + gp) : nullptr;
    }
    bool Finished() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return (VCallU32(m_g, 3) & 0xffu) != 0;
    }
    void ParseSolid(solid_t *pSolid, IVPhysicsKeyHandler *unknownKeyHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(1600);
        memset(M + gs.addr, 0, 1600);
        ScopedKeyParse kp(gs.addr, pSolid,
                          [](uint32_t g, void *h) { MarshalSolidFromGuest(g, static_cast<solid_t *>(h)); },
                          [](const void *h, uint32_t g) { MarshalSolidToGuest(static_cast<const solid_t *>(h), g); });
        ScopedEphemeralProxy khProxy;
        uint32_t a[2] = {gs.addr, khProxy.BindKeyHandler(unknownKeyHandler)};
        VCallU32(m_g, 4, a, 2);
        if (pSolid) MarshalSolidFromGuest(gs.addr, pSolid);
    }
    void ParseFluid(fluid_t *pFluid, IVPhysicsKeyHandler *unknownKeyHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gf(568);
        memset(M + gf.addr, 0, 568);
        ScopedKeyParse kp(gf.addr, pFluid,
                          [](uint32_t g, void *h) { MarshalFluidFromGuest(g, static_cast<fluid_t *>(h)); },
                          [](const void *h, uint32_t g) { MarshalFluidToGuest(static_cast<const fluid_t *>(h), g); });
        ScopedEphemeralProxy khProxy;
        uint32_t a[2] = {gf.addr, khProxy.BindKeyHandler(unknownKeyHandler)};
        VCallU32(m_g, 5, a, 2);
        if (pFluid) MarshalFluidFromGuest(gf.addr, pFluid);
    }
    void ParseRagdollConstraint(constraint_ragdollparams_t *pConstraint, IVPhysicsKeyHandler *unknownKeyHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gc(sizeof(constraint_ragdollparams_t));
        if (pConstraint) memcpy(M + gc.addr, pConstraint, sizeof(*pConstraint));
        ScopedKeyParse kp(gc.addr, pConstraint,
                          [](uint32_t g, void *h) { memcpy(h, M + g, sizeof(constraint_ragdollparams_t)); },
                          [](const void *h, uint32_t g) { memcpy(M + g, h, sizeof(constraint_ragdollparams_t)); });
        ScopedEphemeralProxy khProxy;
        uint32_t a[2] = {gc.addr, khProxy.BindKeyHandler(unknownKeyHandler)};
        VCallU32(m_g, 6, a, 2);
        if (pConstraint) memcpy(pConstraint, M + gc.addr, sizeof(*pConstraint));
    }
    void ParseSurfaceTable(int *table, IVPhysicsKeyHandler *unknownKeyHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gt(128 * sizeof(int));
        if (table) memcpy(M + gt.addr, table, 128 * sizeof(int));
        ScopedKeyParse kp(gt.addr, table,
                          [](uint32_t g, void *h) { memcpy(h, M + g, 128 * sizeof(int)); },
                          [](const void *h, uint32_t g) { memcpy(M + g, h, 128 * sizeof(int)); });
        ScopedEphemeralProxy khProxy;
        uint32_t a[2] = {gt.addr, khProxy.BindKeyHandler(unknownKeyHandler)};
        VCallU32(m_g, 7, a, 2);
        if (table) memcpy(table, M + gt.addr, 128 * sizeof(int));
    }
    void ParseCustom(void *pCustom, IVPhysicsKeyHandler *unknownKeyHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        ScopedEphemeralProxy khProxy;
        uint32_t a[2] = {PtrToToken(pCustom), khProxy.BindKeyHandler(unknownKeyHandler)};
        VCallU32(m_g, 8, a, 2);
    }
    void ParseVehicle(vehicleparams_t *pVehicle, IVPhysicsKeyHandler *unknownKeyHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gv(sizeof(vehicleparams_t));
        if (pVehicle) memcpy(M + gv.addr, pVehicle, sizeof(*pVehicle));
        ScopedKeyParse kp(gv.addr, pVehicle,
                          [](uint32_t g, void *h) { memcpy(h, M + g, sizeof(vehicleparams_t)); },
                          [](const void *h, uint32_t g) { memcpy(M + g, h, sizeof(vehicleparams_t)); });
        ScopedEphemeralProxy khProxy;
        uint32_t a[2] = {gv.addr, khProxy.BindKeyHandler(unknownKeyHandler)};
        VCallU32(m_g, 9, a, 2);
        if (pVehicle) memcpy(pVehicle, M + gv.addr, sizeof(*pVehicle));
    }
    void SkipBlock() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        VCallU32(m_g, 10);
    }
    void ParseCollisionRules(ragdollcollisionrules_t *pRules, IVPhysicsKeyHandler *unknownKeyHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gr(8);
        W32(gr.addr + 0, pRules ? static_cast<uint32_t>(pRules->bSelfCollisions) : 1u);
        W32(gr.addr + 4, pRules ? UnwrapCollisionSet(pRules->pCollisionSet) : 0u);
        ScopedKeyParse kp(gr.addr, pRules,
                          [](uint32_t g, void *h) {
                              auto *r = static_cast<ragdollcollisionrules_t *>(h);
                              r->bSelfCollisions = static_cast<int>(R32(g + 0));
                              r->pCollisionSet = WrapCollisionSet(R32(g + 4));
                          },
                          [](const void *h, uint32_t g) {
                              const auto *r = static_cast<const ragdollcollisionrules_t *>(h);
                              W32(g + 0, static_cast<uint32_t>(r->bSelfCollisions));
                              W32(g + 4, UnwrapCollisionSet(r->pCollisionSet));
                          });
        ScopedEphemeralProxy khProxy;
        uint32_t a[2] = {gr.addr, khProxy.BindKeyHandler(unknownKeyHandler)};
        VCallU32(m_g, 11, a, 2);
        if (pRules) {
            pRules->bSelfCollisions = static_cast<int>(R32(gr.addr + 0));
            pRules->pCollisionSet = WrapCollisionSet(R32(gr.addr + 4));
        }
    }
    void ParseRagdollAnimatedFriction(ragdollanimatedfriction_t *pFriction, IVPhysicsKeyHandler *unknownKeyHandler) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gf(sizeof(ragdollanimatedfriction_t));
        if (pFriction) memcpy(M + gf.addr, pFriction, sizeof(*pFriction));
        ScopedKeyParse kp(gf.addr, pFriction,
                          [](uint32_t g, void *h) { memcpy(h, M + g, sizeof(ragdollanimatedfriction_t)); },
                          [](const void *h, uint32_t g) { memcpy(M + g, h, sizeof(ragdollanimatedfriction_t)); });
        ScopedEphemeralProxy khProxy;
        uint32_t a[2] = {gf.addr, khProxy.BindKeyHandler(unknownKeyHandler)};
        VCallU32(m_g, 12, a, 2);
        if (pFriction) memcpy(pFriction, M + gf.addr, sizeof(*pFriction));
    }
private:
    uint32_t m_g;
    uint32_t m_ownedKeyBuf = 0;
};

class CHavokPhysicsCollision final : public IPhysicsCollision {
public:
    explicit CHavokPhysicsCollision(uint32_t g = 0) : m_g(g) {}

    uint32_t Guest() {
        if (!m_g) m_g = GuestCreateInterface(VPHYSICS_COLLISION_INTERFACE_VERSION);
        return m_g;
    }

    ~CHavokPhysicsCollision() override = default;

    CPhysConvex *ConvexFromVerts(Vector **pVerts, int vertCount) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t g = Guest();
        GuestScratch ptrs(static_cast<uint32_t>(vertCount > 0 ? vertCount * 4 : 4));
        GuestScratch vecs(static_cast<uint32_t>(vertCount > 0 ? vertCount * 12 : 12));
        for (int i = 0; i < vertCount; ++i) {
            uint32_t gv = vecs.addr + static_cast<uint32_t>(i * 12);
            memcpy(M + gv, pVerts[i], 12);
            W32(ptrs.addr + static_cast<uint32_t>(i * 4), gv);
        }
        uint32_t a[2] = {ptrs.addr, static_cast<uint32_t>(vertCount)};
        return GuestToHostOpaque<CPhysConvex>(VCallU32(g, 2, a, 2));
    }

    CPhysConvex *ConvexFromPlanes(float *pPlanes, int planeCount, float mergeDistance) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t g = Guest();
        GuestScratch gp(static_cast<uint32_t>(planeCount > 0 ? planeCount * 16 : 16));
        if (pPlanes && planeCount > 0) memcpy(M + gp.addr, pPlanes, static_cast<size_t>(planeCount) * 16);
        uint32_t a[3] = {gp.addr, static_cast<uint32_t>(planeCount), FloatBits(mergeDistance)};
        return GuestToHostOpaque<CPhysConvex>(VCallU32(g, 3, a, 3));
    }

    float ConvexVolume(CPhysConvex *pConvex) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pConvex)};
        return VCallF32(Guest(), 4, a, 1);
    }

    float ConvexSurfaceArea(CPhysConvex *pConvex) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pConvex)};
        return VCallF32(Guest(), 5, a, 1);
    }

    void SetConvexGameData(CPhysConvex *pConvex, unsigned int gameData) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {HostOpaqueToGuest(pConvex), gameData};
        VCallU32(Guest(), 6, a, 2);
    }

    void ConvexFree(CPhysConvex *pConvex) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pConvex)};
        VCallU32(Guest(), 7, a, 1);
    }

    CPhysConvex *BBoxToConvex(const Vector &mins, const Vector &maxs) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &mins, 12);
        memcpy(M + gs.addr + 12, &maxs, 12);
        uint32_t a[2] = {gs.addr, gs.addr + 12};
        return GuestToHostOpaque<CPhysConvex>(VCallU32(Guest(), 8, a, 2));
    }

    CPhysConvex *ConvexFromConvexPolyhedron(const CPolyhedron &poly) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        // Allocate temporary guest CPolyhedron POD layout (+4..+27) without virtual calls (vphysics reads fields directly)
        uint32_t szVerts = poly.iVertexCount * sizeof(Vector);
        uint32_t szLines = poly.iLineCount * sizeof(Polyhedron_IndexedLine_t);
        uint32_t szIdx = poly.iIndexCount * sizeof(Polyhedron_IndexedLineReference_t);
        uint32_t szPolys = poly.iPolygonCount * sizeof(Polyhedron_IndexedPolygon_t);
        GuestScratch gp(32 + szVerts + szLines + szIdx + szPolys);
        uint32_t off = gp.addr + 32;
        uint32_t gVerts = off; if (szVerts && poly.pVertices) memcpy(M + off, poly.pVertices, szVerts); off += szVerts;
        uint32_t gLines = off; if (szLines && poly.pLines) memcpy(M + off, poly.pLines, szLines); off += szLines;
        uint32_t gIdx = off; if (szIdx && poly.pIndices) memcpy(M + off, poly.pIndices, szIdx); off += szIdx;
        uint32_t gPolys = off; if (szPolys && poly.pPolygons) memcpy(M + off, poly.pPolygons, szPolys);
        W32(gp.addr + 0, 0);
        W32(gp.addr + 4, szVerts ? gVerts : 0);
        W32(gp.addr + 8, szLines ? gLines : 0);
        W32(gp.addr + 12, szIdx ? gIdx : 0);
        W32(gp.addr + 16, szPolys ? gPolys : 0);
        W16(gp.addr + 20, poly.iVertexCount);
        W16(gp.addr + 22, poly.iLineCount);
        W16(gp.addr + 24, poly.iIndexCount);
        W16(gp.addr + 26, poly.iPolygonCount);
        uint32_t a[1] = {gp.addr};
        return GuestToHostOpaque<CPhysConvex>(VCallU32(Guest(), 9, a, 1));
    }

    void ConvexesFromConvexPolygon(const Vector &vPolyNormal, const Vector *pPoints, int iPointCount, CPhysConvex **pOutput) override {
        if (iPointCount <= 0 || !pOutput) return;
        uint64_t totalBytes = 12ULL + static_cast<uint64_t>(iPointCount) * 16ULL;
        if (totalBytes > 0x7FFFFFFFULL) return;
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(static_cast<uint32_t>(totalBytes));
        memcpy(M + gs.addr, &vPolyNormal, 12);
        uint32_t gPts = gs.addr + 12;
        if (pPoints && iPointCount > 0) memcpy(M + gPts, pPoints, static_cast<size_t>(iPointCount) * 12);
        uint32_t gOut = gPts + static_cast<uint32_t>(iPointCount * 12);
        memset(M + gOut, 0, static_cast<size_t>(iPointCount) * 4);
        uint32_t a[4] = {gs.addr, gPts, static_cast<uint32_t>(iPointCount), gOut};
        VCallU32(Guest(), 10, a, 4);
        for (int i = 0; i < iPointCount; ++i) {
            pOutput[i] = GuestToHostOpaque<CPhysConvex>(R32(gOut + static_cast<uint32_t>(i * 4)));
        }
    }

    CPhysPolysoup *PolysoupCreate() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return GuestToHostOpaque<CPhysPolysoup>(VCallU32(Guest(), 11));
    }
    void PolysoupDestroy(CPhysPolysoup *pSoup) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pSoup)};
        VCallU32(Guest(), 12, a, 1);
    }
    void PolysoupAddTriangle(CPhysPolysoup *pSoup, const Vector &aVec, const Vector &bVec, const Vector &cVec, int materialIndex7bits) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(36);
        memcpy(M + gs.addr, &aVec, 12);
        memcpy(M + gs.addr + 12, &bVec, 12);
        memcpy(M + gs.addr + 24, &cVec, 12);
        uint32_t a[5] = {HostOpaqueToGuest(pSoup), gs.addr, gs.addr + 12, gs.addr + 24, static_cast<uint32_t>(materialIndex7bits)};
        VCallU32(Guest(), 13, a, 5);
    }
    CPhysCollide *ConvertPolysoupToCollide(CPhysPolysoup *pSoup, bool useMOPP) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {HostOpaqueToGuest(pSoup), useMOPP ? 1u : 0u};
        return GuestToHostOpaque<CPhysCollide>(VCallU32(Guest(), 14, a, 2));
    }
    CPhysCollide *ConvertConvexToCollide(CPhysConvex **pConvex, int convexCount) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch arr(static_cast<uint32_t>(convexCount > 0 ? convexCount * 4 : 4));
        for (int i = 0; i < convexCount; ++i) W32(arr.addr + static_cast<uint32_t>(i * 4), HostOpaqueToGuest(pConvex[i]));
        uint32_t a[2] = {arr.addr, static_cast<uint32_t>(convexCount)};
        return GuestToHostOpaque<CPhysCollide>(VCallU32(Guest(), 15, a, 2));
    }
    CPhysCollide *ConvertConvexToCollideParams(CPhysConvex **pConvex, int convexCount, const convertconvexparams_t &convertParams) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12 + static_cast<uint32_t>(convexCount > 0 ? convexCount * 4 : 4));
        W8(gs.addr + 0, convertParams.buildOuterConvexHull ? 1 : 0);
        W8(gs.addr + 1, convertParams.buildDragAxisAreas ? 1 : 0);
        W8(gs.addr + 2, convertParams.buildOptimizedTraceTables ? 1 : 0);
        W8(gs.addr + 3, convertParams.checkOptimalTracing ? 1 : 0);
        *reinterpret_cast<float *>(M + gs.addr + 4) = convertParams.dragAreaEpsilon;
        W32(gs.addr + 8, HostOpaqueToGuest(convertParams.pForcedOuterHull));
        uint32_t arr = gs.addr + 12;
        for (int i = 0; i < convexCount; ++i) W32(arr + static_cast<uint32_t>(i * 4), HostOpaqueToGuest(pConvex[i]));
        uint32_t a[3] = {arr, static_cast<uint32_t>(convexCount), gs.addr};
        return GuestToHostOpaque<CPhysCollide>(VCallU32(Guest(), 16, a, 3));
    }
    void DestroyCollide(CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        VCallU32(Guest(), 17, a, 1);
    }
    int CollideSize(CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        return static_cast<int>(VCallU32(Guest(), 18, a, 1));
    }
    int CollideWrite(char *pDest, CPhysCollide *pCollide, bool bSwap) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        int sz = CollideSize(pCollide);
        if (sz <= 0 || !pDest) return 0;
        GuestScratch gb(static_cast<uint32_t>(sz));
        uint32_t a[3] = {gb.addr, HostOpaqueToGuest(pCollide), bSwap ? 1u : 0u};
        int written = static_cast<int>(VCallU32(Guest(), 19, a, 3));
        if (written > 0) memcpy(pDest, M + gb.addr, static_cast<size_t>(written));
        return written;
    }
    CPhysCollide *UnserializeCollide(char *pBuffer, int size, int index) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gb(static_cast<uint32_t>(size > 0 ? size : 4));
        if (pBuffer && size > 0) memcpy(M + gb.addr, pBuffer, static_cast<size_t>(size));
        uint32_t a[3] = {gb.addr, static_cast<uint32_t>(size), static_cast<uint32_t>(index)};
        return GuestToHostOpaque<CPhysCollide>(VCallU32(Guest(), 20, a, 3));
    }
    float CollideVolume(CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        return VCallF32(Guest(), 21, a, 1);
    }
    float CollideSurfaceArea(CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        return VCallF32(Guest(), 22, a, 1);
    }
    Vector CollideGetExtent(const CPhysCollide *pCollide, const Vector &collideOrigin, const QAngle &collideAngles, const Vector &direction) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(48);
        uint32_t sret = gs.addr;
        uint32_t gOrg = gs.addr + 12;
        uint32_t gAng = gs.addr + 24;
        uint32_t gDir = gs.addr + 36;
        memcpy(M + gOrg, &collideOrigin, 12);
        memcpy(M + gAng, &collideAngles, 12);
        memcpy(M + gDir, &direction, 12);
        uint32_t a[4] = {HostOpaqueToGuest(pCollide), gOrg, gAng, gDir};
        VCallSRet(Guest(), 23, sret, a, 4);
        Vector out;
        memcpy(&out, M + sret, 12);
        return out;
    }
    void CollideGetAABB(Vector *pMins, Vector *pMaxs, const CPhysCollide *pCollide, const Vector &collideOrigin, const QAngle &collideAngles) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(48);
        uint32_t gMins = gs.addr, gMaxs = gs.addr + 12, gOrg = gs.addr + 24, gAng = gs.addr + 36;
        memcpy(M + gOrg, &collideOrigin, 12);
        memcpy(M + gAng, &collideAngles, 12);
        uint32_t a[5] = {gMins, gMaxs, HostOpaqueToGuest(pCollide), gOrg, gAng};
        VCallU32(Guest(), 24, a, 5);
        if (pMins) memcpy(pMins, M + gMins, 12);
        if (pMaxs) memcpy(pMaxs, M + gMaxs, 12);
    }
    void CollideGetMassCenter(CPhysCollide *pCollide, Vector *pOutMassCenter) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12);
        uint32_t a[2] = {HostOpaqueToGuest(pCollide), gs.addr};
        VCallU32(Guest(), 25, a, 2);
        if (pOutMassCenter) memcpy(pOutMassCenter, M + gs.addr, 12);
    }
    void CollideSetMassCenter(CPhysCollide *pCollide, const Vector &massCenter) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12);
        memcpy(M + gs.addr, &massCenter, 12);
        uint32_t a[2] = {HostOpaqueToGuest(pCollide), gs.addr};
        VCallU32(Guest(), 26, a, 2);
    }
    Vector CollideGetOrthographicAreas(const CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        VCallSRet(Guest(), 27, gs.addr, a, 1);
        Vector out;
        memcpy(&out, M + gs.addr, 12);
        return out;
    }
    void CollideSetOrthographicAreas(CPhysCollide *pCollide, const Vector &areas) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(12);
        memcpy(M + gs.addr, &areas, 12);
        uint32_t a[2] = {HostOpaqueToGuest(pCollide), gs.addr};
        VCallU32(Guest(), 28, a, 2);
    }
    int CollideIndex(const CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        return static_cast<int>(VCallU32(Guest(), 29, a, 1));
    }
    CPhysCollide *BBoxToCollide(const Vector &mins, const Vector &maxs) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &mins, 12);
        memcpy(M + gs.addr + 12, &maxs, 12);
        uint32_t a[2] = {gs.addr, gs.addr + 12};
        return GuestToHostOpaque<CPhysCollide>(VCallU32(Guest(), 30, a, 2));
    }
    int GetConvexesUsedInCollideable(const CPhysCollide *pCollideable, CPhysConvex **pOutputArray, int iOutputArrayLimit) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch arr(static_cast<uint32_t>(iOutputArrayLimit > 0 ? iOutputArrayLimit * 4 : 4));
        uint32_t a[3] = {HostOpaqueToGuest(pCollideable), arr.addr, static_cast<uint32_t>(iOutputArrayLimit)};
        int cnt = static_cast<int>(VCallU32(Guest(), 31, a, 3));
        for (int i = 0; i < cnt && i < iOutputArrayLimit; ++i) {
            pOutputArray[i] = GuestToHostOpaque<CPhysConvex>(R32(arr.addr + static_cast<uint32_t>(i * 4)));
        }
        return cnt;
    }
    void TraceBox(const Vector &start, const Vector &end, const Vector &mins, const Vector &maxs, const CPhysCollide *pCollide, const Vector &collideOrigin, const QAngle &collideAngles, trace_t *ptr) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        // 6*12 (vecs) + 84 (trace_t) = 156
        GuestScratch gs(160);
        memcpy(M + gs.addr + 0, &start, 12);
        memcpy(M + gs.addr + 12, &end, 12);
        memcpy(M + gs.addr + 24, &mins, 12);
        memcpy(M + gs.addr + 36, &maxs, 12);
        memcpy(M + gs.addr + 48, &collideOrigin, 12);
        memcpy(M + gs.addr + 60, &collideAngles, 12);
        uint32_t gTr = gs.addr + 72;
        memset(M + gTr, 0, 84);
        uint32_t a[8] = {gs.addr + 0, gs.addr + 12, gs.addr + 24, gs.addr + 36, HostOpaqueToGuest(pCollide), gs.addr + 48, gs.addr + 60, gTr};
        VCallU32(Guest(), 32, a, 8);
        if (ptr) MarshalTraceFromGuest(gTr, ptr);
    }
    void TraceBox(const Ray_t &ray, const CPhysCollide *pCollide, const Vector &collideOrigin, const QAngle &collideAngles, trace_t *ptr) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        // 80(ray aligned 16) + 48(mat) + 12(org) + 12(ang) + 84(trace) = 236 (+16 alignment pad)
        GuestScratch gs(256);
        uint32_t gRay = (gs.addr + 15u) & ~15u;
        uint32_t gMat = gRay + 80;
        uint32_t gOrg = gMat + 48;
        uint32_t gAng = gOrg + 12;
        uint32_t gTr = gAng + 12;
        MarshalRayToGuest(ray, gRay, gMat);
        memcpy(M + gOrg, &collideOrigin, 12);
        memcpy(M + gAng, &collideAngles, 12);
        memset(M + gTr, 0, 84);
        uint32_t a[5] = {gRay, HostOpaqueToGuest(pCollide), gOrg, gAng, gTr};
        VCallU32(Guest(), 33, a, 5);
        if (ptr) MarshalTraceFromGuest(gTr, ptr);
    }
    void TraceBox(const Ray_t &ray, unsigned int contentsMask, IConvexInfo *pConvexInfo, const CPhysCollide *pCollide, const Vector &collideOrigin, const QAngle &collideAngles, trace_t *ptr) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(256);
        uint32_t gRay = (gs.addr + 15u) & ~15u;
        uint32_t gMat = gRay + 80;
        uint32_t gOrg = gMat + 48;
        uint32_t gAng = gOrg + 12;
        uint32_t gTr = gAng + 12;
        MarshalRayToGuest(ray, gRay, gMat);
        memcpy(M + gOrg, &collideOrigin, 12);
        memcpy(M + gAng, &collideAngles, 12);
        memset(M + gTr, 0, 84);
        ScopedEphemeralProxy ciProxy;
        uint32_t a[7] = {gRay, contentsMask, ciProxy.BindConvexInfo(pConvexInfo), HostOpaqueToGuest(pCollide), gOrg, gAng, gTr};
        VCallU32(Guest(), 34, a, 7);
        if (ptr) MarshalTraceFromGuest(gTr, ptr);
    }
    void TraceCollide(const Vector &start, const Vector &end, const CPhysCollide *pSweepCollide, const QAngle &sweepAngles, const CPhysCollide *pCollide, const Vector &collideOrigin, const QAngle &collideAngles, trace_t *ptr) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(160);
        memcpy(M + gs.addr + 0, &start, 12);
        memcpy(M + gs.addr + 12, &end, 12);
        memcpy(M + gs.addr + 24, &sweepAngles, 12);
        memcpy(M + gs.addr + 36, &collideOrigin, 12);
        memcpy(M + gs.addr + 48, &collideAngles, 12);
        uint32_t gTr = gs.addr + 60;
        memset(M + gTr, 0, 84);
        uint32_t a[8] = {gs.addr + 0, gs.addr + 12, HostOpaqueToGuest(pSweepCollide), gs.addr + 24, HostOpaqueToGuest(pCollide), gs.addr + 36, gs.addr + 48, gTr};
        VCallU32(Guest(), 35, a, 8);
        if (ptr) MarshalTraceFromGuest(gTr, ptr);
    }
    bool IsBoxIntersectingCone(const Vector &boxAbsMins, const Vector &boxAbsMaxs, const truncatedcone_t &cone) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24 + sizeof(truncatedcone_t));
        memcpy(M + gs.addr, &boxAbsMins, 12);
        memcpy(M + gs.addr + 12, &boxAbsMaxs, 12);
        memcpy(M + gs.addr + 24, &cone, sizeof(cone));
        uint32_t a[3] = {gs.addr, gs.addr + 12, gs.addr + 24};
        return (VCallU32(Guest(), 36, a, 3) & 0xffu) != 0;
    }
    void VCollideLoad(vcollide_t *pOutput, int solidCount, const char *pBuffer, int size, bool swap) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pOutput) return;
        uint32_t gVC = LookupTrackedVCollide(pOutput);
        if (!gVC) gVC = GuestAlloc(16);
        memset(M + gVC, 0, 16);
        GuestScratch gb(static_cast<uint32_t>(size > 0 ? size : 4));
        if (pBuffer && size > 0) memcpy(M + gb.addr, pBuffer, static_cast<size_t>(size));
        uint32_t a[5] = {gVC, static_cast<uint32_t>(solidCount), gb.addr, static_cast<uint32_t>(size), swap ? 1u : 0u};
        VCallU32(Guest(), 37, a, 5);
        TrackVCollide(pOutput, gVC);
    }
    void VCollideUnload(vcollide_t *pVCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pVCollide) return;
        uint32_t gVC = LookupTrackedVCollide(pVCollide);
        if (gVC) {
            uint32_t a[1] = {gVC};
            VCallU32(Guest(), 38, a, 1);
            UntrackVCollide(pVCollide);
        }
        pVCollide->solidCount = 0;
        pVCollide->solids = nullptr;
        pVCollide->pKeyValues = nullptr;
        pVCollide->pUserData = nullptr;
    }
    IVPhysicsKeyParser *VPhysicsKeyParserCreate(const char *pKeyData) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gk = 0;
        if (pKeyData) {
            size_t slen = strlen(pKeyData) + 1;
            if (slen > UINT32_MAX) return nullptr;
            uint32_t len = static_cast<uint32_t>(slen);
            gk = GuestAlloc(len);
            memcpy(M + gk, pKeyData, len);
        }
        uint32_t a[1] = {gk};
        uint32_t gp = VCallU32(Guest(), 39, a, 1);
        if (!gp) {
            if (gk) GuestFree(gk);
            return nullptr;
        }
        return WrapKeyParser(gp, gk);
    }
    IVPhysicsKeyParser *VPhysicsKeyParserCreate(vcollide_t *pVCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gVC = pVCollide ? LookupTrackedVCollide(pVCollide) : 0;
        if (!gVC) {
            if (pVCollide && pVCollide->pKeyValues && pVCollide->isPacked && pVCollide->descSize > 0) {
                uint32_t sz = pVCollide->descSize;
                uint32_t gk = GuestAlloc(sz + 1u);
                memcpy(M + gk, pVCollide->pKeyValues, sz);
                M[gk + sz] = 0;
                uint32_t a[1] = {gk};
                uint32_t gp = VCallU32(Guest(), 39, a, 1);
                if (!gp) {
                    GuestFree(gk);
                    return nullptr;
                }
                return WrapKeyParser(gp, gk);
            }
            return VPhysicsKeyParserCreate(pVCollide ? pVCollide->pKeyValues : nullptr);
        }
        uint32_t a[1] = {gVC};
        return WrapKeyParser(VCallU32(Guest(), 40, a, 1));
    }
    void VPhysicsKeyParserDestroy(IVPhysicsKeyParser *pParser) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pParser) return;
        uint32_t gp = UnwrapKeyParser(pParser);
        uint32_t a[1] = {gp};
        VCallU32(Guest(), 41, a, 1);
        DropKeyParserWrapper(gp);
    }
    int CreateDebugMesh(CPhysCollide const *pCollisionModel, Vector **outVerts) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gp(4);
        W32(gp.addr, 0);
        uint32_t a[2] = {HostOpaqueToGuest(pCollisionModel), gp.addr};
        int cnt = static_cast<int>(VCallU32(Guest(), 42, a, 2));
        uint32_t gVerts = R32(gp.addr);
        if (outVerts) *outVerts = gVerts ? reinterpret_cast<Vector *>(M + gVerts) : nullptr;
        return cnt;
    }
    void DestroyDebugMesh(int vertCount, Vector *outVerts) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!outVerts) return;
        uint32_t a[2] = {static_cast<uint32_t>(vertCount), HostOpaqueToGuest(outVerts)};
        VCallU32(Guest(), 43, a, 2);
    }
    ICollisionQuery *CreateQueryModel(CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        return WrapCollisionQuery(VCallU32(Guest(), 44, a, 1));
    }
    void DestroyQueryModel(ICollisionQuery *pQuery) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pQuery) return;
        uint32_t gq = UnwrapCollisionQuery(pQuery);
        uint32_t a[1] = {gq};
        VCallU32(Guest(), 45, a, 1);
        DropCollisionQueryWrapper(gq);
    }
    IPhysicsCollision *ThreadContextCreate() override {
        return this; // Thread-safe via g_havokMutex
    }
    void ThreadContextDestroy(IPhysicsCollision *) override {}
    CPhysCollide *CreateVirtualMesh(const virtualmeshparams_t &params) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gp(12);
        W32(gp.addr + 0, ProxyVirtualMeshEvent(params.pMeshEventHandler));
        W32(gp.addr + 4, PtrToToken(params.userData));
        W8(gp.addr + 8, params.buildOuterHull ? 1 : 0);
        uint32_t a[1] = {gp.addr};
        return GuestToHostOpaque<CPhysCollide>(VCallU32(Guest(), 48, a, 1));
    }
    bool SupportsVirtualMesh() override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return (VCallU32(Guest(), 49) & 0xffu) != 0;
    }
    bool GetBBoxCacheSize(int *pCachedSize, int *pCachedCount) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(8);
        uint32_t a[2] = {gs.addr, gs.addr + 4};
        bool ok = (VCallU32(Guest(), 50, a, 2) & 0xffu) != 0;
        if (pCachedSize) *pCachedSize = static_cast<int>(R32(gs.addr));
        if (pCachedCount) *pCachedCount = static_cast<int>(R32(gs.addr + 4));
        return ok;
    }
    CPolyhedron *PolyhedronFromConvex(CPhysConvex * const pConvex, bool bUseTempPolyhedron) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {HostOpaqueToGuest(pConvex), bUseTempPolyhedron ? 1u : 0u};
        uint32_t gPoly = VCallU32(Guest(), 51, a, 2);
        if (!gPoly) return nullptr;
        CPolyhedron *hostPoly = CopyGuestPolyhedronToHost(gPoly);
        if (!bUseTempPolyhedron) {
            VCallU32(gPoly, 2); // CPolyhedron::Release()
        }
        return hostPoly;
    }
    void OutputDebugInfo(const CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        VCallU32(Guest(), 52, a, 1);
    }
    unsigned int ReadStat(int statID) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {static_cast<uint32_t>(statID)};
        return VCallU32(Guest(), 53, a, 1);
    }
    float CollideGetRadius(const CPhysCollide *pCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        return VCallF32(Guest(), 54, a, 1);
    }
    void *VCollideAllocUserData(vcollide_t *pVCollide, size_t userDataSize) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pVCollide || userDataSize > UINT32_MAX) return nullptr;
        uint32_t gVC = LookupTrackedVCollide(pVCollide);
        if (!gVC) return nullptr;
        uint32_t a[2] = {gVC, static_cast<uint32_t>(userDataSize)};
        uint32_t gp = VCallU32(Guest(), 55, a, 2);
        SyncVCollideFromGuest(gVC, pVCollide);
        return gp ? reinterpret_cast<void *>(M + gp) : nullptr;
    }
    void VCollideFreeUserData(vcollide_t *pVCollide) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        if (!pVCollide) return;
        uint32_t gVC = LookupTrackedVCollide(pVCollide);
        if (gVC) {
            uint32_t a[1] = {gVC};
            VCallU32(Guest(), 56, a, 1);
            SyncVCollideFromGuest(gVC, pVCollide);
        }
        pVCollide->pUserData = nullptr;
    }
    void VCollideCheck(vcollide_t *pVCollide, const char *pName) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gVC = pVCollide ? LookupTrackedVCollide(pVCollide) : 0;
        if (!gVC) return;
        uint32_t gn = pName ? GuestStrdup(pName) : 0;
        uint32_t a[2] = {gVC, gn};
        VCallU32(Guest(), 57, a, 2);
        if (gn) GuestFree(gn);
    }
    void TraceBox(const Vector &, const Vector &, const Vector &, const Vector &, const IPhysics2ActorArray *, const Vector &, const QAngle &, trace_t *ptr) override {
        if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
    }
    void TraceBox(const Ray_t &, const IPhysics2ActorArray *, const Vector &, const QAngle &, trace_t *ptr) override {
        if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
    }
    void TraceBox(const Ray_t &, unsigned int, IConvexInfo *, const IPhysics2ActorArray *, const Vector &, const QAngle &, trace_t *ptr) override {
        if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
    }
    void TraceBox(const Ray_t &, unsigned int, IConvexInfo *, const Physics2VCollide_t *, const Vector &, const QAngle &, trace_t *ptr) override {
        if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
    }
    int TraceRay(const Ray_t &ray, unsigned int contentsMask, const CConvexHullList *pHullList, const Vector &collideOrigin, const QAngle &collideAngles, trace_t *ptr) override {
        if (!pHullList || pHullList->m_nConvexHulls <= 0 || !pHullList->m_pHull || !pHullList->m_pVerts) {
            if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
            return -1;
        }
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        int hullCount = pHullList->m_nConvexHulls;
        int64_t maxVertEnd = 0;
        for (int i = 0; i < hullCount; ++i) {
            if (pHullList->m_pHull[i].m_nVertStart < 0 || pHullList->m_pHull[i].m_nVertCount < 0) {
                if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
                return -1;
            }
            int64_t end = static_cast<int64_t>(pHullList->m_pHull[i].m_nVertStart) + pHullList->m_pHull[i].m_nVertCount;
            if (end > maxVertEnd) maxVertEnd = end;
        }
        uint64_t totalBytes = 264ULL + static_cast<uint64_t>(hullCount) * 16ULL + static_cast<uint64_t>(maxVertEnd) * 12ULL;
        if (maxVertEnd <= 0 || totalBytes > 0x7FFFFFFFULL) {
            if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
            return -1;
        }
        uint32_t hullsBytes = static_cast<uint32_t>(hullCount) * 16u;
        uint32_t vertsBytes = static_cast<uint32_t>(maxVertEnd) * 12u;
        // 16(align pad) + 80(ray) + 48(mat) + 12(org) + 12(ang) + 84(trace) + 12(list)
        GuestScratch gs(264u + hullsBytes + vertsBytes);
        uint32_t gRay = (gs.addr + 15u) & ~15u;
        uint32_t gMat = gRay + 80u;
        uint32_t gOrg = gMat + 48u;
        uint32_t gAng = gOrg + 12u;
        uint32_t gTr = gAng + 12u;
        uint32_t gList = gTr + 84u;
        uint32_t gHulls = gList + 12u;
        uint32_t gVerts = gHulls + hullsBytes;
        MarshalRayToGuest(ray, gRay, gMat);
        memcpy(M + gOrg, &collideOrigin, 12);
        memcpy(M + gAng, &collideAngles, 12);
        memset(M + gTr, 0, 84);
        memcpy(M + gHulls, pHullList->m_pHull, hullsBytes);
        memcpy(M + gVerts, pHullList->m_pVerts, vertsBytes);
        W32(gList + 0, static_cast<uint32_t>(hullCount));
        W32(gList + 4, gVerts);
        W32(gList + 8, gHulls);
        uint32_t a[6] = {gRay, contentsMask, gList, gOrg, gAng, gTr};
        uint32_t ret = VCallU32(Guest(), 62, a, 6);
        if (ptr) MarshalTraceFromGuest(gTr, ptr);
        return static_cast<int>(ret);
    }
    void TraceBox(const Ray_t &, const Physics2VCollide_t *, const Vector &, const QAngle &, trace_t *ptr) override {
        if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
    }
    void TraceBox2(const Ray_t &, CPhysics2Shape *, const Vector &, const QAngle &, trace_t *ptr) override {
        if (ptr) { memset(ptr, 0, sizeof(*ptr)); ptr->fraction = 1.0f; }
    }
    void CopyMassProperties(CPhysCollide *pOut, const CPhysCollide *pIn) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[2] = {HostOpaqueToGuest(pOut), HostOpaqueToGuest(pIn)};
        VCallU32(Guest(), 65, a, 2);
    }
    CPhysCollide *CreateCapsule(const Vector &v0, const Vector &v1, float flRadius) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(24);
        memcpy(M + gs.addr, &v0, 12);
        memcpy(M + gs.addr + 12, &v1, 12);
        uint32_t a[3] = {gs.addr, gs.addr + 12, FloatBits(flRadius)};
        return GuestToHostOpaque<CPhysCollide>(VCallU32(Guest(), 66, a, 3));
    }
    float GetExtraRadius(const CPhysCollide *pCollide) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t g = const_cast<CHavokPhysicsCollision *>(this)->Guest();
        uint32_t a[1] = {HostOpaqueToGuest(pCollide)};
        return VCallF32(g, 67, a, 1);
    }
private:
    uint32_t m_g;
};

class CHavokSurfaceProps final : public IPhysicsSurfaceProps {
public:
    uint32_t Guest() {
        if (!m_g) m_g = GuestCreateInterface(VPHYSICS_SURFACEPROPS_INTERFACE_VERSION);
        return m_g;
    }

    ~CHavokSurfaceProps() override = default;

    int ParseSurfaceData(const char *pFilename, const char *pTextfile) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gf = pFilename ? GuestStrdup(pFilename) : 0;
        uint32_t gt = pTextfile ? GuestStrdup(pTextfile) : 0;
        uint32_t a[2] = {gf, gt};
        int rc = static_cast<int>(VCallU32(Guest(), 2, a, 2));
        if (gf) GuestFree(gf);
        if (gt) GuestFree(gt);
        return rc;
    }
    int SurfacePropCount() const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        return static_cast<int>(VCallU32(const_cast<CHavokSurfaceProps *>(this)->Guest(), 3));
    }
    int GetSurfaceIndex(const char *pSurfacePropName) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t gn = pSurfacePropName ? GuestStrdup(pSurfacePropName) : 0;
        uint32_t a[1] = {gn};
        int idx = static_cast<int>(VCallU32(Guest(), 4, a, 1));
        if (gn) GuestFree(gn);
        return idx;
    }
    void GetPhysicsProperties(int surfaceDataIndex, float *density, float *thickness, float *friction, float *elasticity) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(16);
        uint32_t a[5] = {static_cast<uint32_t>(surfaceDataIndex), gs.addr, gs.addr + 4, gs.addr + 8, gs.addr + 12};
        VCallU32(const_cast<CHavokSurfaceProps *>(this)->Guest(), 5, a, 5);
        if (density) memcpy(density, M + gs.addr, 4);
        if (thickness) memcpy(thickness, M + gs.addr + 4, 4);
        if (friction) memcpy(friction, M + gs.addr + 8, 4);
        if (elasticity) memcpy(elasticity, M + gs.addr + 12, 4);
    }
    surfacedata_t *GetSurfaceData(int surfaceDataIndex) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {static_cast<uint32_t>(surfaceDataIndex)};
        uint32_t gp = VCallU32(Guest(), 6, a, 1);
        return gp ? reinterpret_cast<surfacedata_t *>(M + gp) : nullptr;
    }
    const char *GetString(unsigned short stringTableIndex) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {stringTableIndex};
        uint32_t gp = VCallU32(const_cast<CHavokSurfaceProps *>(this)->Guest(), 7, a, 1);
        return gp ? reinterpret_cast<const char *>(M + gp) : "";
    }
    const char *GetPropName(int surfaceDataIndex) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {static_cast<uint32_t>(surfaceDataIndex)};
        uint32_t gp = VCallU32(const_cast<CHavokSurfaceProps *>(this)->Guest(), 8, a, 1);
        return gp ? reinterpret_cast<const char *>(M + gp) : "";
    }
    void SetWorldMaterialIndexTable(int *pMapArray, int mapSize) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gm(static_cast<uint32_t>(mapSize > 0 ? mapSize * 4 : 4));
        if (pMapArray && mapSize > 0) memcpy(M + gm.addr, pMapArray, static_cast<size_t>(mapSize) * 4);
        uint32_t a[2] = {pMapArray ? gm.addr : 0u, static_cast<uint32_t>(mapSize)};
        VCallU32(Guest(), 9, a, 2);
    }
    void GetPhysicsParameters(int surfaceDataIndex, surfacephysicsparams_t *pParamsOut) const override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        GuestScratch gs(sizeof(surfacephysicsparams_t));
        uint32_t a[2] = {static_cast<uint32_t>(surfaceDataIndex), gs.addr};
        VCallU32(const_cast<CHavokSurfaceProps *>(this)->Guest(), 10, a, 2);
        if (pParamsOut) memcpy(pParamsOut, M + gs.addr, sizeof(*pParamsOut));
    }
    void SetSurfaceIndexAutoCreate(bool bAutoCreate) override {
        std::lock_guard<std::recursive_mutex> lk(g_havokMutex);
        uint32_t a[1] = {bAutoCreate ? 1u : 0u};
        VCallU32(Guest(), 11, a, 1);
    }
private:
    uint32_t m_g = 0;
};

static std::unordered_map<uint32_t, CHavokCollisionQuery *> g_queryWrappers;
static std::unordered_map<uint32_t, CHavokKeyParser *> g_keyWrappers;
static CHavokPhysicsCollision g_collisionSingleton;
static CHavokSurfaceProps g_surfacePropsSingleton;

} // namespace

ICollisionQuery *WrapCollisionQuery(uint32_t g) {
    if (!g) return nullptr;
    auto it = g_queryWrappers.find(g);
    if (it != g_queryWrappers.end()) return it->second;
    auto *w = new CHavokCollisionQuery(g);
    g_queryWrappers[g] = w;
    return w;
}
uint32_t UnwrapCollisionQuery(const ICollisionQuery *h) {
    return h ? static_cast<const CHavokCollisionQuery *>(h)->Guest() : 0;
}
void DropCollisionQueryWrapper(uint32_t g) {
    auto it = g_queryWrappers.find(g);
    if (it != g_queryWrappers.end()) {
        delete it->second;
        g_queryWrappers.erase(it);
    }
}

IVPhysicsKeyParser *WrapKeyParser(uint32_t g, uint32_t ownedKeyBuf) {
    if (!g) return nullptr;
    auto it = g_keyWrappers.find(g);
    if (it != g_keyWrappers.end()) {
        if (ownedKeyBuf) it->second->SetOwnedKeyBuf(ownedKeyBuf);
        return it->second;
    }
    auto *w = new CHavokKeyParser(g, ownedKeyBuf);
    g_keyWrappers[g] = w;
    return w;
}
uint32_t UnwrapKeyParser(const IVPhysicsKeyParser *h) {
    return h ? static_cast<const CHavokKeyParser *>(h)->Guest() : 0;
}
void DropKeyParserWrapper(uint32_t g) {
    auto it = g_keyWrappers.find(g);
    if (it != g_keyWrappers.end()) {
        delete it->second;
        g_keyWrappers.erase(it);
    }
}

IPhysicsCollision *GetCollisionSingleton() { return &g_collisionSingleton; }
IPhysicsSurfaceProps *GetSurfacePropsSingleton() { return &g_surfacePropsSingleton; }

} // namespace havok_bridge
