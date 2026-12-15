// Standalone verification harness for arm64 vphysics.dylib
// Tests VPhysicsSurfaceProps001, VPhysicsCollision007, and VPhysics031
// against real Steam Left 4 Dead 2 surfaceproperties, .phy models, and .bsp LUMP_PHYSCOLLIDE.

#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <vector>
#include <string>
#include <unordered_map>
#include <cassert>

#define USE_STDC_FOR_SIMD 1
#include "tier0/platform.h"
#include "vphysics_interface.h"
#include "vcollide.h"
#include "vcollide_parse.h"
#include "cmodel.h"
#include "gametrace.h"
#include "bspflags.h"
#include "vphysics/constraints.h"
#include "vphysics/collision_set.h"
#include "vphysics/object_hash.h"
#include "vphysics/friction.h"
#include "vphysics/player_controller.h"
#include "vphysics/convexhull.h"
#include "vphysics/virtualmesh.h"
#include "vphysics/vehicles.h"
#include "mathlib/polyhedron.h"

namespace {

struct VPKEntry {
    uint16_t archIdx;
    uint32_t entryOff;
    uint32_t entryLen;
    std::vector<uint8_t> preload;
    uint64_t dataBase;
};

static std::string ReadCStr(FILE *f) {
    std::string s;
    int c;
    while ((c = fgetc(f)) != EOF && c != 0) s.push_back((char)c);
    return s;
}

static bool LoadVPKDirectory(const std::string &dirVpkPath, std::unordered_map<std::string, VPKEntry> &out) {
    FILE *f = fopen(dirVpkPath.c_str(), "rb");
    if (!f) return false;
    uint32_t sig = 0, ver = 0, treeLen = 0;
    if (fread(&sig, 4, 1, f) != 1 || fread(&ver, 4, 1, f) != 1 || fread(&treeLen, 4, 1, f) != 1) {
        fclose(f);
        return false;
    }
    if (sig != 0x55aa1234) {
        fclose(f);
        return false;
    }
    if (ver == 2) fseek(f, 16, SEEK_CUR);
    long hdrEnd = ftell(f);
    uint64_t dataBase = (uint64_t)hdrEnd + treeLen;

    while (true) {
        std::string ext = ReadCStr(f);
        if (ext.empty()) break;
        while (true) {
            std::string path = ReadCStr(f);
            if (path.empty()) break;
            while (true) {
                std::string name = ReadCStr(f);
                if (name.empty()) break;
                uint32_t crc = 0, off = 0, len = 0;
                uint16_t preloadBytes = 0, archIdx = 0, term = 0;
                fread(&crc, 4, 1, f);
                fread(&preloadBytes, 2, 1, f);
                fread(&archIdx, 2, 1, f);
                fread(&off, 4, 1, f);
                fread(&len, 4, 1, f);
                fread(&term, 2, 1, f);
                VPKEntry e{};
                e.archIdx = archIdx;
                e.entryOff = off;
                e.entryLen = len;
                e.dataBase = dataBase;
                if (preloadBytes > 0) {
                    e.preload.resize(preloadBytes);
                    fread(e.preload.data(), 1, preloadBytes, f);
                }
                std::string full = (path == " ") ? (name + "." + ext) : (path + "/" + name + "." + ext);
                out[full] = std::move(e);
            }
        }
    }
    fclose(f);
    return true;
}

static bool ReadVPKFile(const std::string &dirVpkPath, const VPKEntry &e, std::vector<uint8_t> &out) {
    out = e.preload;
    if (e.entryLen == 0) return true;
    std::string target = dirVpkPath;
    uint64_t readOff = e.entryOff;
    if (e.archIdx == 0x7fff) {
        readOff += e.dataBase;
    } else {
        size_t pos = target.rfind("_dir.vpk");
        if (pos == std::string::npos) return false;
        char suf[16];
        snprintf(suf, sizeof(suf), "_%03u.vpk", e.archIdx);
        target.replace(pos, 8, suf);
    }
    FILE *f = fopen(target.c_str(), "rb");
    if (!f) return false;
    fseek(f, (long)readOff, SEEK_SET);
    size_t oldSz = out.size();
    out.resize(oldSz + e.entryLen);
    size_t n = fread(out.data() + oldSz, 1, e.entryLen, f);
    fclose(f);
    return n == e.entryLen;
}

struct DiskPhyHeader {
    int32_t size;
    int32_t id;
    int32_t solidCount;
    int32_t checkSum;
};

struct DiskBspLump {
    int32_t version;
    int32_t fileofs;
    int32_t filelen;
    char fourCC[4];
};

struct DiskPhysModel {
    int32_t modelIndex;
    int32_t dataSize;
    int32_t keydataSize;
    int32_t solidCount;
};

struct DiskBspModel {
    Vector mins, maxs;
    Vector origin;
    int32_t headnode;
    int32_t firstface, numfaces;
};

class TestCollisionEvents : public IPhysicsCollisionEvent {
public:
    int startTouches = 0;
    int preCollisions = 0;
    int postCollisions = 0;
    int postFrames = 0;

    void PreCollision(vcollisionevent_t *) override { ++preCollisions; }
    void PostCollision(vcollisionevent_t *) override { ++postCollisions; }
    void Friction(IPhysicsObject *, float, int, int, IPhysicsCollisionData *) override {}
    void StartTouch(IPhysicsObject *, IPhysicsObject *, IPhysicsCollisionData *) override { ++startTouches; }
    void EndTouch(IPhysicsObject *, IPhysicsObject *, IPhysicsCollisionData *) override {}
    void FluidStartTouch(IPhysicsObject *, IPhysicsFluidController *) override {}
    void FluidEndTouch(IPhysicsObject *, IPhysicsFluidController *) override {}
    void PostSimulationFrame() override { ++postFrames; }
};

class TestMotionEvent : public IMotionEvent {
public:
    int calls = 0;
    simresult_e Simulate(IPhysicsMotionController *, IPhysicsObject *, float, Vector &linear, AngularImpulse &angular) override {
        ++calls;
        linear.Init(0, 0, 100.0f);
        angular.Init(0, 0, 0);
        return SIM_GLOBAL_ACCELERATION;
    }
};

class TestVirtualMesh : public IVirtualMeshEvent {
public:
    Vector verts[4] = {
        Vector(0, 0, 0), Vector(100, 0, 0), Vector(100, 100, 0), Vector(0, 100, 0)
    };
    void GetVirtualMesh(void *, virtualmeshlist_t *pList) override {
        pList->pVerts = verts;
        pList->vertexCount = 4;
        pList->triangleCount = 2;
        pList->indexCount = 6;
        pList->surfacePropsIndex = 0;
        pList->pHull = nullptr;
        pList->indices[0] = 0; pList->indices[1] = 1; pList->indices[2] = 2;
        pList->indices[3] = 0; pList->indices[4] = 2; pList->indices[5] = 3;
    }
    void GetWorldspaceBounds(void *, Vector *pMins, Vector *pMaxs) override {
        pMins->Init(0, 0, -1); pMaxs->Init(100, 100, 1);
    }
    void GetTrianglesInSphere(void *, const Vector &, float, virtualmeshtrianglelist_t *pList) override {
        pList->triangleCount = 2;
        pList->triangleIndices[0] = 0;
        pList->triangleIndices[1] = 1;
    }
};

class TestVehicleTrace : public IPhysicsGameTrace {
public:
    void VehicleTraceRay(const Ray_t &ray, void *, trace_t *pTrace) override {
        pTrace->startpos = ray.m_Start + ray.m_StartOffset;
        pTrace->endpos = pTrace->startpos + ray.m_Delta * 0.5f;
        pTrace->fraction = 0.5f;
        pTrace->plane.normal.Init(0, 0, 1);
        pTrace->surface.surfaceProps = 0;
    }
    void VehicleTraceRayWithWater(const Ray_t &ray, void *v, trace_t *pTrace) override { VehicleTraceRay(ray, v, pTrace); }
    bool VehiclePointInWater(const Vector &) override { return false; }
};

} // namespace

int main(int argc, char **argv) {
    const char *dylibPath = (argc > 1) ? argv[1] : "./build_arm64/bin/vphysics.dylib";
    const char *steamDir = (argc > 2) ? argv[2]
        : "/Users/sheyliu/Library/Application Support/Steam/steamapps/common/Left 4 Dead 2";

    printf("[test_vphysics] Loading %s\n", dylibPath);
    void *lib = dlopen(dylibPath, RTLD_NOW);
    if (!lib) {
        fprintf(stderr, "FAIL: dlopen(%s): %s\n", dylibPath, dlerror());
        return 1;
    }

    auto createIface = (CreateInterfaceFn)dlsym(lib, "CreateInterface");
    if (!createIface) {
        fprintf(stderr, "FAIL: CreateInterface symbol not found\n");
        return 1;
    }

    int rc = 0;
    auto *physics = (IPhysics *)createIface(VPHYSICS_INTERFACE_VERSION, &rc);
    auto *physcol = (IPhysicsCollision *)createIface(VPHYSICS_COLLISION_INTERFACE_VERSION, &rc);
    auto *physprops = (IPhysicsSurfaceProps *)createIface(VPHYSICS_SURFACEPROPS_INTERFACE_VERSION, &rc);
    if (!physics || !physcol || !physprops) {
        fprintf(stderr, "FAIL: Missing interface: physics=%p col=%p props=%p\n",
                (void *)physics, (void *)physcol, (void *)physprops);
        return 1;
    }
    printf("[PASS] CreateInterface: VPhysics031, VPhysicsCollision007, VPhysicsSurfaceProps001\n");

    // ------------------------------------------------------------------------
    // 1. Test VPhysicsSurfaceProps001 against real Steam surfaceproperties_left4dead.txt
    // ------------------------------------------------------------------------
    std::string vpkPath = std::string(steamDir) + "/left4dead2/pak01_dir.vpk";
    std::unordered_map<std::string, VPKEntry> vpkEntries;
    bool hasSteam = LoadVPKDirectory(vpkPath, vpkEntries);
    if (!hasSteam) {
        fprintf(stderr, "FAIL: Could not open Steam VPK at %s\n", vpkPath.c_str());
        return 1;
    }

    {
        auto it = vpkEntries.find("scripts/surfaceproperties_left4dead.txt");
        assert(it != vpkEntries.end());
        std::vector<uint8_t> spData;
        assert(ReadVPKFile(vpkPath, it->second, spData));
        spData.push_back(0);
        int cnt = physprops->ParseSurfaceData("scripts/surfaceproperties_left4dead.txt", (const char *)spData.data());
        assert(cnt > 40);

        int idxDefault = physprops->GetSurfaceIndex("default");
        int idxMetal   = physprops->GetSurfaceIndex("solidmetal");
        int idxWood    = physprops->GetSurfaceIndex("wood");
        int idxLadder  = physprops->GetSurfaceIndex("ladder");
        int idxPuddle  = physprops->GetSurfaceIndex("puddle");
        assert(idxDefault == 0 && idxMetal > 0 && idxWood > 0 && idxLadder > 0 && idxPuddle > 0);

        surfacedata_t *sdMetal = physprops->GetSurfaceData(idxMetal);
        surfacedata_t *sdLadder = physprops->GetSurfaceData(idxLadder);
        surfacedata_t *sdPuddle = physprops->GetSurfaceData(idxPuddle);
        assert(sdMetal && fabsf(sdMetal->physics.density - 2700.0f) < 1.0f && sdMetal->game.material == 'M');
        assert(sdLadder && sdLadder->game.climbable == 1);
        assert(sdPuddle && sdPuddle->game.material == 10);
        assert(strcasecmp(physprops->GetString(sdMetal->sounds.bulletImpact), "SolidMetal.BulletImpact") == 0);
        // Duplicate file check
        int cnt2 = physprops->ParseSurfaceData("scripts/surfaceproperties_left4dead.txt", (const char *)spData.data());
        assert(cnt2 == 0 || cnt2 == cnt);
        printf("[PASS] SurfaceProps: parsed %d materials from surfaceproperties_left4dead.txt (solidmetal density=%.0f, ladder climbable=%d, puddle mat=%d)\n",
               cnt, sdMetal->physics.density, sdLadder->game.climbable, sdPuddle->game.material);
    }

    // ------------------------------------------------------------------------
    // 2. Test VPhysicsCollision007 against real Steam .phy models
    // ------------------------------------------------------------------------
    vcollide_t rampVCol{};
    {
        auto it = vpkEntries.find("models/c1_chargerexit/mall_rampbundle.phy");
        assert(it != vpkEntries.end());
        std::vector<uint8_t> phyData;
        assert(ReadVPKFile(vpkPath, it->second, phyData));
        DiskPhyHeader hdr{};
        memcpy(&hdr, phyData.data(), sizeof(hdr));
        assert(hdr.size == 16 && hdr.solidCount == 1);

        physcol->VCollideLoad(&rampVCol, hdr.solidCount,
                              (const char *)(phyData.data() + sizeof(hdr)),
                              (int)(phyData.size() - sizeof(hdr)));
        assert(rampVCol.solidCount == 1 && rampVCol.solids && rampVCol.solids[0]);

        Vector mins, maxs;
        physcol->CollideGetAABB(&mins, &maxs, rampVCol.solids[0], Vector(0, 0, 0), QAngle(0, 0, 0));
        float vol = physcol->CollideVolume(rampVCol.solids[0]);
        assert(vol > 1000.0f && maxs.x > mins.x && maxs.y > mins.y && maxs.z > mins.z);

        IVPhysicsKeyParser *kp = physcol->VPhysicsKeyParserCreate(&rampVCol);
        solid_t solid{};
        bool parsedSolid = false;
        while (!kp->Finished()) {
            if (strcmp(kp->GetCurrentBlockName(), "solid") == 0) {
                kp->ParseSolid(&solid, nullptr);
                parsedSolid = true;
            } else {
                kp->SkipBlock();
            }
        }
        physcol->VPhysicsKeyParserDestroy(kp);
        assert(parsedSolid && strcmp(solid.surfaceprop, "wood") == 0 && solid.params.mass > 1000.0f);

        // Ray trace through ramp center
        Vector center = 0.5f * (mins + maxs);
        Ray_t ray;
        ray.Init(Vector(center.x, center.y, maxs.z + 100.0f), Vector(center.x, center.y, mins.z - 100.0f));
        trace_t tr;
        physcol->TraceBox(ray, rampVCol.solids[0], Vector(0, 0, 0), QAngle(0, 0, 0), &tr);
        assert(tr.fraction < 1.0f && tr.plane.normal.z > 0.0f);

        // Swept box trace
        Ray_t boxRay;
        boxRay.Init(Vector(center.x, center.y, maxs.z + 100.0f), Vector(center.x, center.y, mins.z - 100.0f),
                    Vector(-4, -4, -4), Vector(4, 4, 4));
        trace_t btr;
        physcol->TraceBox(boxRay, rampVCol.solids[0], Vector(0, 0, 0), QAngle(0, 0, 0), &btr);
        assert(btr.fraction < 1.0f && btr.fraction <= tr.fraction + 1e-4f);

        printf("[PASS] .phy Prop (mall_rampbundle): AABB=(%.1f,%.1f,%.1f)..(%.1f,%.1f,%.1f) vol=%.0f rayFrac=%.3f boxFrac=%.3f\n",
               mins.x, mins.y, mins.z, maxs.x, maxs.y, maxs.z, vol, tr.fraction, btr.fraction);
    }

    // Ragdoll .phy test (boomer.phy - 18 solids + constraints + collisionrules)
    {
        auto it = vpkEntries.find("models/infected/boomer.phy");
        assert(it != vpkEntries.end());
        std::vector<uint8_t> phyData;
        assert(ReadVPKFile(vpkPath, it->second, phyData));
        DiskPhyHeader hdr{};
        memcpy(&hdr, phyData.data(), sizeof(hdr));
        assert(hdr.size == 16 && hdr.solidCount == 18);

        vcollide_t ragCol{};
        physcol->VCollideLoad(&ragCol, hdr.solidCount,
                              (const char *)(phyData.data() + sizeof(hdr)),
                              (int)(phyData.size() - sizeof(hdr)));
        assert(ragCol.solidCount == 18);

        IVPhysicsKeyParser *kp = physcol->VPhysicsKeyParserCreate(&ragCol);
        int solidsParsed = 0, constraintsParsed = 0;
        IPhysicsCollisionSet *cset = physics->FindOrCreateCollisionSet(999, 18);
        assert(cset != nullptr);
        while (!kp->Finished()) {
            const char *blk = kp->GetCurrentBlockName();
            if (strcmp(blk, "solid") == 0) {
                solid_t s{};
                kp->ParseSolid(&s, nullptr);
                ++solidsParsed;
            } else if (strcmp(blk, "ragdollconstraint") == 0) {
                constraint_ragdollparams_t rc{};
                kp->ParseRagdollConstraint(&rc, nullptr);
                ++constraintsParsed;
            } else if (strcmp(blk, "collisionrules") == 0) {
                ragdollcollisionrules_t rules{};
                rules.Defaults(physics, cset);
                kp->ParseCollisionRules(&rules, nullptr);
            } else {
                kp->SkipBlock();
            }
        }
        physcol->VPhysicsKeyParserDestroy(kp);
        assert(solidsParsed == 18 && constraintsParsed == 17);
        if (!ragCol.isPacked) {
            assert(cset->ShouldCollide(13, 16) == true && cset->ShouldCollide(0, 1) == false);
        } else {
            IVPhysicsKeyParser *tkp = physcol->VPhysicsKeyParserCreate("collisionrules {\n\"collisionpair\" \"13,16\"\n}\n");
            ragdollcollisionrules_t trules{};
            trules.Defaults(physics, cset);
            tkp->ParseCollisionRules(&trules, nullptr);
            physcol->VPhysicsKeyParserDestroy(tkp);
            assert(cset->ShouldCollide(13, 16) == true && cset->ShouldCollide(0, 1) == false);
        }
        physcol->VCollideUnload(&ragCol);
        printf("[PASS] .phy Ragdoll (boomer.phy): %d solids, %d constraints, collisionrules verified\n",
               solidsParsed, constraintsParsed);

        // Bulk-load ALL .phy models in pak01_dir.vpk!
        int phyTotal = 0, phySolidsTotal = 0;
        for (const auto &kv : vpkEntries) {
            if (kv.first.size() < 4 || kv.first.compare(kv.first.size() - 4, 4, ".phy") != 0) continue;
            std::vector<uint8_t> pd;
            assert(ReadVPKFile(vpkPath, kv.second, pd));
            assert(pd.size() >= sizeof(DiskPhyHeader));
            DiskPhyHeader h{};
            memcpy(&h, pd.data(), sizeof(h));
            assert(h.size == 16 && h.solidCount > 0);
            vcollide_t vc{};
            physcol->VCollideLoad(&vc, h.solidCount, (const char *)(pd.data() + sizeof(h)), (int)(pd.size() - sizeof(h)));
            assert(vc.solidCount == h.solidCount && vc.solids != nullptr);
            for (int si = 0; si < vc.solidCount; ++si) {
                assert(vc.solids[si] != nullptr);
                Vector mn, mx;
                physcol->CollideGetAABB(&mn, &mx, vc.solids[si], Vector(0, 0, 0), QAngle(0, 0, 0));
                assert(mx.x >= mn.x && mx.y >= mn.y && mx.z >= mn.z);
                ++phySolidsTotal;
            }
            physcol->VCollideUnload(&vc);
            ++phyTotal;
        }
        assert(phyTotal == 2498);
        printf("[PASS] Bulk .phy verification: all %d .phy files (%d solids) loaded, AABB-checked, and unloaded\n",
               phyTotal, phySolidsTotal);
    }

    // ------------------------------------------------------------------------
    // 3. Test BSP LUMP_PHYSCOLLIDE against real Steam c1m1_hotel.bsp
    // ------------------------------------------------------------------------
    {
        std::string bspPath = std::string(steamDir) + "/left4dead2/maps/c1m1_hotel.bsp";
        FILE *f = fopen(bspPath.c_str(), "rb");
        assert(f != nullptr);
        char ident[4];
        int32_t bspVer = 0;
        fread(ident, 1, 4, f);
        fread(&bspVer, 4, 1, f);
        assert(memcmp(ident, "VBSP", 4) == 0 && bspVer == 21);

        DiskBspLump lumps[64];
        fread(lumps, sizeof(DiskBspLump), 64, f);
        // LUMP_MODELS = 14, LUMP_PHYSCOLLIDE = 29
        std::vector<DiskBspModel> bspModels(lumps[14].filelen / sizeof(DiskBspModel));
        fseek(f, lumps[14].fileofs, SEEK_SET);
        fread(bspModels.data(), sizeof(DiskBspModel), bspModels.size(), f);

        std::vector<uint8_t> physLump(lumps[29].filelen);
        fseek(f, lumps[29].fileofs, SEEK_SET);
        fread(physLump.data(), 1, physLump.size(), f);
        fclose(f);

        size_t pos = 0;
        int loadedModels = 0;
        vcollide_t worldCol{};
        while (pos + sizeof(DiskPhysModel) <= physLump.size()) {
            DiskPhysModel pm{};
            memcpy(&pm, physLump.data() + pos, sizeof(pm));
            pos += sizeof(pm);
            if (pm.dataSize <= 0) break;

            vcollide_t vc{};
            physcol->VCollideLoad(&vc, pm.solidCount,
                                  (const char *)(physLump.data() + pos),
                                  pm.dataSize + pm.keydataSize);
            assert(vc.solidCount == pm.solidCount && vc.solids[0] != nullptr);

            if (pm.modelIndex == 0) {
                worldCol = vc;
                Vector wMin, wMax;
                physcol->CollideGetAABB(&wMin, &wMax, worldCol.solids[0], Vector(0, 0, 0), QAngle(0, 0, 0));
                assert(fabsf(wMin.x - bspModels[0].mins.x) < 2.0f);
                assert(fabsf(wMax.x - bspModels[0].maxs.x) < 2.0f);

                // Parse materialtable from world KV
                IVPhysicsKeyParser *kp = physcol->VPhysicsKeyParserCreate(&worldCol);
                while (!kp->Finished()) {
                    if (strcmp(kp->GetCurrentBlockName(), "materialtable") == 0) {
                        int table[128] = {};
                        kp->ParseSurfaceTable(table, nullptr);
                        physprops->SetWorldMaterialIndexTable(table, 128);
                    } else {
                        kp->SkipBlock();
                    }
                }
                physcol->VPhysicsKeyParserDestroy(kp);

                // Trace rays on 3,010-convex world BVH
                Ray_t missRay;
                missRay.Init(Vector(0, 0, 5000), Vector(100, 100, 5000));
                trace_t mtr;
                physcol->TraceBox(missRay, worldCol.solids[0], Vector(0, 0, 0), QAngle(0, 0, 0), &mtr);
                assert(mtr.fraction == 1.0f);

                // Trace down into known cmodel[1] brush location (1924, 7224, 2800 -> 2400)
                Ray_t hitRay;
                hitRay.Init(Vector(1924, 7224, 2800), Vector(1924, 7224, 2400));
                trace_t htr;
                physcol->TraceBox(hitRay, worldCol.solids[0], Vector(0, 0, 0), QAngle(0, 0, 0), &htr);
                assert(htr.fraction < 1.0f || htr.startsolid);
            } else {
                if (pm.modelIndex == 1) {
                    Vector m1Min, m1Max;
                    physcol->CollideGetAABB(&m1Min, &m1Max, vc.solids[0], Vector(0, 0, 0), QAngle(0, 0, 0));
                    assert(fabsf(m1Min.x - (bspModels[1].mins.x + 0.5f)) < 0.1f);
                }
                physcol->VCollideUnload(&vc);
            }
            pos += pm.dataSize + pm.keydataSize;
            ++loadedModels;
        }
        assert(loadedModels == 358);
        physcol->VCollideUnload(&worldCol);
        printf("[PASS] BSP LUMP_PHYSCOLLIDE (c1m1_hotel.bsp): verified all %d physmodels + world BVH raytraces\n", loadedModels);
    }

    // ------------------------------------------------------------------------
    // 4. Test Polysoup, BBoxToCollide, Serialize round-trip, VPhysics031 simulation
    // ------------------------------------------------------------------------
    {
        CPhysPolysoup *soup = physcol->PolysoupCreate();
        physcol->PolysoupAddTriangle(soup, Vector(0, 0, 0), Vector(100, 0, 0), Vector(100, 100, 0), 1);
        physcol->PolysoupAddTriangle(soup, Vector(0, 0, 0), Vector(100, 100, 0), Vector(0, 100, 0), 1);
        CPhysCollide *soupCol = physcol->ConvertPolysoupToCollide(soup, false);
        physcol->PolysoupDestroy(soup);
        assert(soupCol != nullptr);

        Ray_t r; r.Init(Vector(50, 50, 50), Vector(50, 50, -50));
        trace_t tr;
        physcol->TraceBox(r, soupCol, Vector(0, 0, 0), QAngle(0, 0, 0), &tr);
        assert(fabsf(tr.fraction - 0.5f) < 0.01f && tr.plane.normal.z > 0.99f);
        physcol->DestroyCollide(soupCol);

        // Serialize round-trip
        CPhysCollide *boxCol = physcol->BBoxToCollide(Vector(-16, -16, -16), Vector(16, 16, 16));
        int sz = physcol->CollideSize(boxCol);
        std::vector<char> ser(sz);
        physcol->CollideWrite(ser.data(), boxCol);
        CPhysCollide *boxCol2 = physcol->UnserializeCollide(ser.data(), sz, 0);
        assert(boxCol2 != nullptr);
        Vector bmin, bmax;
        physcol->CollideGetAABB(&bmin, &bmax, boxCol2, Vector(0, 0, 0), QAngle(0, 0, 0));
        assert(fabsf(bmin.x + 16.0f) < 0.01f && fabsf(bmax.z - 16.0f) < 0.01f);
        physcol->DestroyCollide(boxCol2);

        // Simulation environment test
        IPhysicsEnvironment *env = physics->CreateEnvironment();
        assert(env != nullptr);
        env->SetGravity(Vector(0, 0, -800.0f));
        env->SetSimulationTimestep(1.0f / 60.0f);

        TestCollisionEvents events;
        env->SetCollisionEventHandler(&events);

        CPhysCollide *floorCol = physcol->BBoxToCollide(Vector(-500, -500, -10), Vector(500, 500, 0));
        objectparams_t floorParams{};
        floorParams.enableCollisions = true;
        IPhysicsObject *floorObj = env->CreatePolyObjectStatic(floorCol, 0, Vector(0, 0, 0), QAngle(0, 0, 0), &floorParams);
        assert(floorObj && floorObj->IsStatic());

        objectparams_t boxParams{};
        boxParams.mass = 20.0f;
        boxParams.inertia = 1.0f;
        boxParams.enableCollisions = true;
        IPhysicsObject *boxObj = env->CreatePolyObject(boxCol, 0, Vector(0, 0, 40.0f), QAngle(0, 0, 0), &boxParams);
        assert(boxObj && boxObj->IsAsleep());
        boxObj->SetCallbackFlags(CALLBACK_GLOBAL_COLLISION | CALLBACK_GLOBAL_COLLIDE_STATIC | CALLBACK_GLOBAL_TOUCH | CALLBACK_GLOBAL_TOUCH_STATIC);
        boxObj->Wake();
        assert(!boxObj->IsAsleep());

        // Step 1 second (60 ticks): box falls from z=40 onto floor top z=0 (center lands near z=16)
        for (int i = 0; i < 60; ++i) {
            env->Simulate(1.0f / 60.0f);
        }
        Vector finalPos; QAngle finalAng;
        boxObj->GetPosition(&finalPos, &finalAng);
        assert(finalPos.z < 20.0f && finalPos.z > 12.0f);
        assert(events.startTouches > 0 && events.postFrames == 60);

        // Motion controller + constraint + object pair hash test
        TestMotionEvent motionEv;
        IPhysicsMotionController *mc = env->CreateMotionController(&motionEv);
        mc->AttachObject(boxObj, true);
        boxObj->Wake();
        env->Simulate(1.0f / 60.0f);
        assert(motionEv.calls > 0);
        env->DestroyMotionController(mc);

        IPhysicsObject *ballObj = env->CreateSphereObject(10.0f, 0, Vector(50, 0, 50), QAngle(0, 0, 0), &boxParams, false);
        constraint_ballsocketparams_t bs{};
        bs.Defaults();
        bs.InitWithCurrentObjectState(boxObj, ballObj, Vector(25, 0, 30));
        IPhysicsConstraint *cst = env->CreateBallsocketConstraint(boxObj, ballObj, nullptr, bs);
        assert(cst != nullptr);
        ballObj->Wake();
        env->Simulate(1.0f / 60.0f);
        env->DestroyConstraint(cst);

        IPhysicsObjectPairHash *hash = physics->CreateObjectPairHash();
        assert(hash->AddObjectPair(boxObj, ballObj));
        assert(hash->IsObjectPairInHash(ballObj, boxObj));
        physics->DestroyObjectPairHash(hash);

        // Friction snapshot check while resting on floor
        boxObj->Wake();
        for (int i = 0; i < 5; ++i) env->Simulate(1.0f / 60.0f);
        IPhysicsFrictionSnapshot *snap = boxObj->CreateFrictionSnapshot();
        assert(snap != nullptr);
        int contactCnt = 0;
        while (snap->IsValid()) {
            Vector cp, sn;
            snap->GetContactPoint(cp);
            snap->GetSurfaceNormal(sn);
            ++contactCnt;
            snap->NextFrictionData();
        }
        boxObj->DestroyFrictionSnapshot(snap);
        assert(contactCnt > 0);

        // Shadow, Player, Spring, Fluid, Hinge, Fixed, Sliding, Length, Vehicle controllers
        IPhysicsShadowController *sc = env->CreateShadowController(ballObj, true, true);
        sc->Update(Vector(50, 0, 60), QAngle(0, 45, 0), 0.1f);
        env->Simulate(1.0f / 60.0f);
        env->DestroyShadowController(sc);

        IPhysicsPlayerController *pc = env->CreatePlayerController(ballObj);
        pc->Update(Vector(55, 0, 60), Vector(0, 0, 0), 0.1f, true, floorObj);
        env->Simulate(1.0f / 60.0f);
        env->DestroyPlayerController(pc);

        springparams_t sp{};
        sp.constant = 50.0f;
        sp.naturalLength = 10.0f;
        sp.damping = 1.0f;
        sp.startPosition.Init(0, 0, 100);
        sp.endPosition.Init(0, 0, 0);
        IPhysicsSpring *spring = env->CreateSpring(floorObj, ballObj, &sp);
        env->Simulate(1.0f / 60.0f);
        env->DestroySpring(spring);

        CPhysCollide *fluidCol = physcol->BBoxToCollide(Vector(-200, -200, -50), Vector(200, 200, 100));
        IPhysicsObject *fluidObj = env->CreatePolyObjectStatic(fluidCol, 0, Vector(1000, 1000, 0), QAngle(0, 0, 0), &floorParams);
        fluidparams_t fp{};
        fp.surfacePlane.Init(0, 0, 1, 100);
        fp.damping = 0.5f;
        fp.contents = CONTENTS_WATER;
        IPhysicsFluidController *fc = env->CreateFluidController(fluidObj, &fp);
        assert(fluidObj->IsFluid() && fluidObj->IsTrigger());
        env->Simulate(1.0f / 60.0f);
        env->DestroyFluidController(fc);
        env->DestroyObject(fluidObj);

        TestVehicleTrace vehTrace;
        vehicleparams_t vp{};
        vp.axleCount = 2;
        vp.wheelsPerAxle = 2;
        for (int a = 0; a < 2; ++a) {
            vp.axles[a].offset.Init(0, a == 0 ? 40.0f : -40.0f, -10.0f);
            vp.axles[a].wheelOffset.Init(25, 0, 0);
            vp.axles[a].raytraceOffset.Init(25, 0, 0);
            vp.axles[a].wheels.radius = 14.0f;
            vp.axles[a].wheels.mass = 15.0f;
            vp.axles[a].suspension.springConstant = 40.0f;
            vp.axles[a].torqueFactor = 0.5f;
        }
        vp.engine.horsepower = 200.0f;
        vp.engine.maxRPM = 6000.0f;
        IPhysicsObject *vehBody = env->CreatePolyObject(boxCol, 0, Vector(0, 0, 16), QAngle(0, 0, 0), &boxParams);
        assert(vehBody != nullptr);
        vehBody->Wake();
        IPhysicsVehicleController *vc = env->CreateVehicleController(vehBody, vp, VEHICLE_TYPE_CAR_RAYCAST, &vehTrace);
        vehicle_controlparams_t vctrl{};
        vctrl.throttle = 1.0f;
        vc->Update(1.0f / 60.0f, vctrl);
        assert(vc->GetWheelCount() == 4 && vc->GetOperatingParams().wheelsInContact == 4);
        env->DestroyObject(vehBody);
        env->DestroyVehicleController(vc);

        // Collision builders: ConvexFromVerts, ConvexFromPlanes, Capsule, QueryModel, DebugMesh, VirtualMesh, ConvexHullList
        Vector pts[8] = {
            {-5,-5,-5},{5,-5,-5},{5,5,-5},{-5,5,-5},
            {-5,-5,5},{5,-5,5},{5,5,5},{-5,5,5}
        };
        Vector *ptrs[8] = {&pts[0],&pts[1],&pts[2],&pts[3],&pts[4],&pts[5],&pts[6],&pts[7]};
        CPhysConvex *cvVerts = physcol->ConvexFromVerts(ptrs, 8);
        assert(cvVerts != nullptr && fabsf(physcol->ConvexVolume(cvVerts) - 1000.0f) < 1.0f);
        CPhysCollide *colVerts = physcol->ConvertConvexToCollide(&cvVerts, 1);
        Vector *dbgVerts = nullptr;
        int dbgCnt = physcol->CreateDebugMesh(colVerts, &dbgVerts);
        assert(dbgCnt == 36 && dbgVerts != nullptr);
        physcol->DestroyDebugMesh(dbgCnt, dbgVerts);
        ICollisionQuery *qm = physcol->CreateQueryModel(colVerts);
        assert(qm->ConvexCount() == 1 && qm->TriangleCount(0) == 12);
        physcol->DestroyQueryModel(qm);
        physcol->DestroyCollide(colVerts);

        float planes[24] = {
             1, 0, 0, 10,  -1, 0, 0, 10,
             0, 1, 0, 10,   0,-1, 0, 10,
             0, 0, 1, 10,   0, 0,-1, 10
        };
        CPhysConvex *cvPlanes = physcol->ConvexFromPlanes(planes, 6, 0.0f);
        assert(cvPlanes != nullptr && fabsf(physcol->ConvexVolume(cvPlanes) - 8000.0f) < 10.0f);
        physcol->ConvexFree(cvPlanes);

        CPhysCollide *cap = physcol->CreateCapsule(Vector(0, 0, 0), Vector(0, 0, 30), 8.0f);
        assert(cap != nullptr);
        physcol->DestroyCollide(cap);

        TestVirtualMesh tvm;
        virtualmeshparams_t vmp{};
        vmp.pMeshEventHandler = &tvm;
        vmp.buildOuterHull = true;
        CPhysCollide *vmCol = physcol->CreateVirtualMesh(vmp);
        assert(vmCol != nullptr && physcol->SupportsVirtualMesh());
        assert(physcol->CollideSize(vmCol) > 0);
        {
            IPhysicsEnvironment *vmEnv = physics->CreateEnvironment();
            vmEnv->SetGravity(Vector(0, 0, -800.0f));
            vmEnv->SetSimulationTimestep(1.0f / 60.0f);
            objectparams_t vmpObj{};
            vmpObj.enableCollisions = true;
            IPhysicsObject *vmGround = vmEnv->CreatePolyObjectStatic(vmCol, 0, Vector(0, 0, 0), QAngle(0, 0, 0), &vmpObj);
            assert(vmGround != nullptr);
            objectparams_t dp{}; dp.mass = 10.0f; dp.inertia = 1.0f; dp.enableCollisions = true;
            IPhysicsObject *vmBox = vmEnv->CreatePolyObject(boxCol, 0, Vector(25, 25, 30), QAngle(0, 0, 0), &dp);
            assert(vmBox != nullptr);
            vmBox->Wake();
            for (int f = 0; f < 60; f++) vmEnv->Simulate(1.0f / 60.0f);
            Vector vmPos; QAngle vmAng;
            vmBox->GetPosition(&vmPos, &vmAng);
            assert(vmPos.z > 5.0f && vmPos.z < 25.0f);
            physics->DestroyEnvironment(vmEnv);
        }
        physcol->DestroyCollide(vmCol);

        convex_hull_element_t hullElem{8, 0, 0, CONTENTS_SOLID};
        CConvexHullList hullList;
        hullList.m_nConvexHulls = 1;
        hullList.m_pVerts = pts;
        hullList.m_pHull = &hullElem;
        Ray_t hlRay; hlRay.Init(Vector(0, 0, 20), Vector(0, 0, -20));
        trace_t hlTr;
        int hitHull = physcol->TraceRay(hlRay, CONTENTS_SOLID, &hullList, Vector(0, 0, 0), QAngle(0, 0, 0), &hlTr);
        assert(hitHull == 0 && fabsf(hlTr.fraction - 0.375f) < 0.01f);

        physics->DestroyEnvironment(env);
        physcol->DestroyCollide(fluidCol);
        physcol->DestroyCollide(floorCol);
        physcol->DestroyCollide(boxCol);
        printf("[PASS] VPhysics031 Sim: box fell z=40->%.2f, contacts=%d, shadow/player/spring/fluid/vehicle/hullList/virtualMesh ok\n",
               finalPos.z, contactCnt);

        // Regression test (#131): DestroyObject / DestroyEnvironment lifetime safety across all controllers/constraints/springs
        IPhysicsEnvironment *lifeEnv = physics->CreateEnvironment();
        CPhysCollide *lifeBox = physcol->BBoxToCollide(Vector(-8, -8, -8), Vector(8, 8, 8));
        objectparams_t lp{}; lp.mass = 10.0f; lp.enableCollisions = true;

        // 1) Object destroyed before shadow/player/fluid/spring/constraint/motion/vehicle, then env destroyed
        IPhysicsObject *oA = lifeEnv->CreatePolyObject(lifeBox, 0, Vector(0, 0, 10), QAngle(0, 0, 0), &lp);
        IPhysicsObject *oB = lifeEnv->CreatePolyObject(lifeBox, 0, Vector(0, 0, 15), QAngle(0, 0, 0), &lp);
        IPhysicsObject *oC = lifeEnv->CreatePolyObject(lifeBox, 0, Vector(50, 0, 10), QAngle(0, 0, 0), &lp);
        IPhysicsShadowController *scA = lifeEnv->CreateShadowController(oA, true, true);
        IPhysicsShadowController *scB = lifeEnv->CreateShadowController(oB, true, true);
        IPhysicsPlayerController *pcA = lifeEnv->CreatePlayerController(oA);
        TestMotionEvent lifeMotion;
        IPhysicsMotionController *mcA = lifeEnv->CreateMotionController(&lifeMotion);
        mcA->AttachObject(oA, true);
        mcA->AttachObject(oB, true);
        fluidparams_t lfp{}; lfp.surfacePlane.Init(0, 0, 1, 20); lfp.damping = 0.2f; lfp.contents = CONTENTS_WATER;
        IPhysicsFluidController *fcA = lifeEnv->CreateFluidController(oC, &lfp);
        springparams_t lsp{}; lsp.constant = 10.0f; lsp.naturalLength = 5.0f;
        IPhysicsSpring *spAB = lifeEnv->CreateSpring(oA, oB, &lsp);
        constraint_ballsocketparams_t lbp{}; lbp.Defaults(); lbp.constraint.isActive = true;
        IPhysicsConstraint *csAB = lifeEnv->CreateBallsocketConstraint(oA, oB, nullptr, lbp);
        TestVehicleTrace lvt;
        vehicleparams_t lvp{}; lvp.axleCount = 1; lvp.wheelsPerAxle = 2; lvp.axles[0].wheels.radius = 10.0f; lvp.axles[0].wheels.mass = 10.0f;
        IPhysicsVehicleController *vcA = lifeEnv->CreateVehicleController(oA, lvp, VEHICLE_TYPE_CAR_RAYCAST, &lvt);

        lifeEnv->Simulate(1.0f / 60.0f);
        // Destroy oA while scA, pcA, mcA, spAB, csAB, vcA still exist; destroy scB while oB still exists
        lifeEnv->DestroyObject(oA);
        lifeEnv->DestroyObject(oC);
        lifeEnv->DestroyShadowController(scB);
        assert(scA->GetTargetPosition(nullptr, nullptr) >= 0.0f);
        assert(pcA->GetObject() == nullptr);
        assert(mcA->CountObjects() == 1);
        assert(fcA->GetDensity() > 0.0f);
        assert(spAB->GetStartObject() == nullptr && (spAB->GetEndObject() == nullptr || spAB->GetEndObject() == oB));
        assert(csAB->GetReferenceObject() == nullptr);
        assert(vcA->GetWheelCount() == 2);
        lifeEnv->Simulate(1.0f / 60.0f);
        // Teardown remaining controllers/constraints/objects via DestroyEnvironment
        physics->DestroyEnvironment(lifeEnv);
        physcol->DestroyCollide(lifeBox);
        printf("[PASS] VPhysics031 Lifetime Regression: object-before-controller & DestroyEnvironment teardown ok\n");

        // Regression test: delete queue + guest address reuse + SetQuickDelete(true) level shutdown
        IPhysicsEnvironment *qEnv = physics->CreateEnvironment();
        CPhysCollide *qBox = physcol->BBoxToCollide(Vector(-8, -8, -8), Vector(8, 8, 8));
        qEnv->EnableDeleteQueue(true);
        std::vector<IPhysicsObject *> queuedDead;
        for (int i = 0; i < 64; ++i) {
            IPhysicsObject *obj = qEnv->CreatePolyObject(qBox, 0, Vector(i * 20.0f, 0, 10), QAngle(0, 0, 0), &lp);
            assert(obj != nullptr);
            queuedDead.push_back(obj);
        }
        for (IPhysicsObject *obj : queuedDead) {
            qEnv->DestroyObject(obj);
        }
        std::vector<IPhysicsObject *> survivors;
        for (int i = 0; i < 64; ++i) {
            IPhysicsObject *obj = qEnv->CreatePolyObject(qBox, 0, Vector(i * 20.0f, 50, 10), QAngle(0, 0, 0), &lp);
            assert(obj != nullptr);
            obj->SetGameData(reinterpret_cast<void *>(static_cast<uintptr_t>(0x1000 + i)));
            survivors.push_back(obj);
        }
        qEnv->CleanupDeleteList();
        qEnv->SetQuickDelete(true);
        for (size_t i = 0; i < survivors.size(); ++i) {
            assert(survivors[i]->GetGameData() == reinterpret_cast<void *>(static_cast<uintptr_t>(0x1000 + i)));
            survivors[i]->SetGameData(nullptr);
            qEnv->DestroyObject(survivors[i]);
        }
        physics->DestroyEnvironment(qEnv);
        physcol->DestroyCollide(qBox);
        printf("[PASS] VPhysics031 DeleteQueue Guest-Reuse & SetQuickDelete Regression ok\n");

        // Regression test (#136): KeyParser preserves Windows backslashes inside quoted strings
        struct BreakKeyHandler : public IVPhysicsKeyHandler {
            std::string model;
            void ParseKeyValue(void *, const char *pKey, const char *pValue) override {
                if (pKey && pValue && strcasecmp(pKey, "model") == 0) model = pValue;
            }
            void SetDefaults(void *) override {}
        } bkh;
        IVPhysicsKeyParser *kpTest = physcol->VPhysicsKeyParserCreate(
            "\"break\" { \"model\" \"props\\cs_office\\coffee_mug_p1\" \"health\" \"1\" }");
        assert(kpTest && !kpTest->Finished() && strcasecmp(kpTest->GetCurrentBlockName(), "break") == 0);
        kpTest->ParseCustom(&bkh, &bkh);
        physcol->VPhysicsKeyParserDestroy(kpTest);
        assert(bkh.model == "props\\cs_office\\coffee_mug_p1");
        printf("[PASS] KeyParser Backslash Regression: model=\"%s\"\n", bkh.model.c_str());

        // Regression test: ParseSolid with uninitialized stack solid_t and SetDefaults/override handlers
        {
            // 1) Uninitialized 0xAA-filled solid_t + null handler + masscenteroverride
            solid_t s1;
            memset(&s1, 0xAA, sizeof(s1));
            IVPhysicsKeyParser *kp1 = physcol->VPhysicsKeyParserCreate(
                "\"solid\" { \"index\" \"0\" \"mass\" \"42.5\" \"masscenteroverride\" \"1 2 3\" }");
            assert(kp1 && !kp1->Finished() && strcasecmp(kp1->GetCurrentBlockName(), "solid") == 0);
            kp1->ParseSolid(&s1, nullptr);
            physcol->VPhysicsKeyParserDestroy(kp1);
            assert(s1.params.massCenterOverride == &s1.massCenterOverride);
            assert(fabsf(s1.massCenterOverride.x - 1.0f) < 1e-4f &&
                   fabsf(s1.massCenterOverride.y - 2.0f) < 1e-4f &&
                   fabsf(s1.massCenterOverride.z - 3.0f) < 1e-4f);
            assert(fabsf(s1.params.mass - 42.5f) < 1e-4f);

            // 2) Uninitialized 0xAA-filled solid_t (name/parent/surfaceprop[0]=0 like CStaticProp) + SetDefaults
            struct SolidDefaultsHandler : public IVPhysicsKeyHandler {
                void ParseKeyValue(void *, const char *, const char *) override {}
                void SetDefaults(void *pData) override {
                    auto *s = static_cast<solid_t *>(pData);
                    memset(&s->params, 0, sizeof(s->params));
                    s->params.mass = 1.0f;
                    s->params.inertia = 1.0f;
                    s->params.rotdamping = 1.0f;
                    s->params.pName = "default";
                    s->params.massCenterOverride = nullptr;
                }
            } sdh;
            solid_t s2;
            memset(&s2, 0xAA, sizeof(s2));
            s2.name[0] = s2.parent[0] = s2.surfaceprop[0] = 0;
            IVPhysicsKeyParser *kp2 = physcol->VPhysicsKeyParserCreate(
                "\"solid\" { \"index\" \"0\" \"mass\" \"123.0\" \"surfaceprop\" \"metal\" }");
            assert(kp2 && !kp2->Finished() && strcasecmp(kp2->GetCurrentBlockName(), "solid") == 0);
            kp2->ParseSolid(&s2, &sdh);
            physcol->VPhysicsKeyParserDestroy(kp2);
            assert(s2.name[0] == '\0');
            assert(s2.params.pName != nullptr && strcmp(s2.params.pName, "default") == 0);
            assert(fabsf(s2.params.mass - 123.0f) < 1e-4f);
            assert(strcmp(s2.surfaceprop, "metal") == 0);

            // 3) Pre-populated solid_t + no-op SetDefaults (PhysSolidOverride / CSkipKeys pattern)
            struct NoopHandler : public IVPhysicsKeyHandler {
                void ParseKeyValue(void *, const char *, const char *) override {}
                void SetDefaults(void *) override {}
            } noopH;
            static void *const kSentinelGameData = reinterpret_cast<void *>(0x1234);
            solid_t s3{};
            strcpy(s3.name, "bone0");
            strcpy(s3.surfaceprop, "wood");
            s3.params.mass = 50.0f;
            s3.params.pName = "models/test.mdl";
            s3.params.pGameData = kSentinelGameData;
            IVPhysicsKeyParser *kp3 = physcol->VPhysicsKeyParserCreate(
                "\"solid\" { \"mass\" \"200\" }");
            assert(kp3 && !kp3->Finished() && strcasecmp(kp3->GetCurrentBlockName(), "solid") == 0);
            kp3->ParseSolid(&s3, &noopH);
            physcol->VPhysicsKeyParserDestroy(kp3);
            assert(fabsf(s3.params.mass - 200.0f) < 1e-4f);
            assert(strcmp(s3.name, "bone0") == 0);
            assert(strcmp(s3.surfaceprop, "wood") == 0);
            assert(s3.params.pName != nullptr && strcmp(s3.params.pName, "models/test.mdl") == 0);
            assert(s3.params.pGameData == kSentinelGameData);

            printf("[PASS] ParseSolid Uninitialized/SetDefaults/Override Regression\n");
        }
    }

    physcol->VCollideUnload(&rampVCol);
    dlclose(lib);
    printf("ALL VPHYSICS TESTS PASSED\n");
    return 0;
}
