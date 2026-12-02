// roadcheck -- are there really SEVERAL roads, or only one that is drawn twice?
//
// A scene holds as many roads as the author draws (see RoadSet.hpp), and every
// way that can go wrong is a way that looks fine in the viewport for a while:
//
//   1. Only the last road is graded. Every road cuts its corridor into the SAME
//      terrain edit field, absolute deltas over the base terrain, and a build
//      that stops at the selected one -- or one that erases the cells another
//      road wrote -- leaves a road hanging over the natural ground. The ribbon is
//      drawn either way. You find out by driving into the gap.
//   2. Building twice is not the same as building once. The corridors are cut
//      from the bare terrain every time on purpose; if any of it accumulates
//      instead, a road sinks a little further every Build.
//   3. Only one road is ground. The ground query is what a craft stands on, and
//      one that answers for the selected road alone drops a car through the
//      second one.
//   4. The scene file keeps one road. Save and load is where a list quietly
//      becomes a single object again -- and the road that is gone is gone.
//   5. Deleting a road destroys it. The undo history borrows RoadSystem
//      pointers, so a delete that frees one is a crash on Ctrl+Z, which is the
//      one moment the author is already unhappy.
//   6. The vegetation mows a strip between two roads. Their centrelines travel to
//      the vegetation as one polyline, and without a break marker the gap between
//      road A's end and road B's start is treated as road.
//   7. The ground query answers with the road OVERHEAD. Two roads exist so one
//      can cross another; a query that returns the highest of them hands the
//      craft driving underneath the deck of the flyover.
//
// ...and then the junctions, which are found rather than authored (see
// RoadJunction.hpp) and so have their own ways of being wrong:
//
//   8. One meeting reported as four. At two-metre sampling a crossing hits from
//      several neighbouring segment pairs, and stacked aprons pull the profile
//      twice.
//   9. The two branches do not actually meet. Each road smooths its profile out
//      of the base terrain on its own, so they miss by decimetres unless they are
//      pulled together -- and the pull has to stay local, or a junction would
//      flatten the road either side of it.
//  10. The escape hatch closes. Lifting one branch past the clearance is how an
//      author asks for an over/under, and it is the only way they have.
//  11. A ring reports a junction at its own start line, where the sampled
//      centreline lands back on sample 0 -- or a figure-of-eight reports none.
//  12. A road running alongside another and stopping there is read as a T.
//  13. Building twice stops being identical once a two-pass build is in front of
//      it. This is the one the whole design is most likely to break.
//  14. The apron is scenery: drawn, but not something a craft stands on.
//  14b. There is a GAP where the ribbon stops and the apron has not started.
//      The ribbon is cut by whole quads, so a hole decided one sample at a time
//      runs a sample further than it was meant to -- two metres of daylight, and
//      the first thing anyone sees.
//  15. Junctions exist only after a Build -- a scene load re-lofts through
//      rebuildMeshes and would come back with holes where the crossings were.
//
// None of that is visible by looking at one screenshot, so it is measured here.
// A GL context is opened because a RoadSystem owns materials and textures; no
// pixel is ever drawn.
//
//   roadcheck [shaderDir]
// Exits non-zero if any measurement fails.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <utility>
#include <filesystem>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <nlohmann/json.hpp>

#include <fitzel/asset/AssetDatabase.hpp>
#include <fitzel/core/Window.hpp>
#include <fitzel/graphics/Shader.hpp>
#include <fitzel/graphics/Texture.hpp>
#include <fitzel/rhi/Device.hpp>
#include <fitzel/world/Terrain.hpp>

#include "../src/LevelGen.hpp"
#include "../src/RoadSet.hpp"
#include "../src/RoadEdit.hpp"
#include "../src/ViewportFrame.hpp"
#include "../src/CitySystem.hpp"
#include "../src/SandboxMath.hpp"

namespace fs = std::filesystem;

namespace {

int g_fails = 0;

void fail(const char* what, const std::string& detail) {
    std::printf("[FAIL] %s: %s\n", what, detail.c_str());
    ++g_fails;
}
void pass(const char* what, const std::string& detail) {
    std::printf("  ok   %s -- %s\n", what, detail.c_str());
}
void check(bool ok, const char* what, const std::string& detail) {
    if (ok) pass(what, detail); else fail(what, detail);
}

// A straight run of control points down the world's Z axis at `x`.
std::vector<glm::vec2> straightRun(float x, float z0, float z1, int n) {
    std::vector<glm::vec2> pts;
    for (int i = 0; i < n; ++i)
        pts.push_back({x, glm::mix(z0, z1, static_cast<float>(i) / (n - 1))});
    return pts;
}

// The same run turned ninety degrees: along X at `z`.
std::vector<glm::vec2> acrossRun(float z, float x0, float x1, int n) {
    std::vector<glm::vec2> pts;
    for (int i = 0; i < n; ++i)
        pts.push_back({glm::mix(x0, x1, static_cast<float>(i) / (n - 1)), z});
    return pts;
}

void setRoad(RoadSystem& r, const std::string& name,
             const std::vector<glm::vec2>& pts, float width) {
    r.name = name;
    r.clearPoints();
    for (const glm::vec2& p : pts)
        r.insertPoint(static_cast<int>(r.roadPts.size()), p);
    r.width = width;
}

// Is (x,z) under any triangle of this mesh, seen from straight above? That is
// what a gap in the carriageway IS: a place you can look down and find terrain
// where there should be asphalt. Plan view rather than a raycast, because the
// apron and the ribbon overlap in height by a centimetre by design and a gap is
// a hole in their FOOTPRINT, not in their stacking.
bool coveredInPlan(const std::vector<glm::vec3>& v,
                   const std::vector<std::uint32_t>& idx, glm::vec2 p) {
    auto side = [](glm::vec2 a, glm::vec2 b, glm::vec2 c) {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    };
    // In BARYCENTRIC coordinates, with a tolerance -- not in raw cross products.
    // A probe on a shared edge (and a road probed at its own samples is on one
    // every time) gets a signed area of nothing from both triangles either side,
    // and the sign of nothing is a coin toss: the first version of this reported
    // one hole in a road that had none.
    for (std::size_t t = 0; t + 2 < idx.size(); t += 3) {
        const glm::vec2 a(v[idx[t]].x,     v[idx[t]].z);
        const glm::vec2 b(v[idx[t + 1]].x, v[idx[t + 1]].z);
        const glm::vec2 c(v[idx[t + 2]].x, v[idx[t + 2]].z);
        const float area = side(a, b, c);
        if (std::fabs(area) < 1e-9f) continue;          // a sliver, not a surface
        const float u = side(a, b, p) / area;
        const float w = side(b, c, p) / area;
        const float z = side(c, a, p) / area;
        if (u >= -1e-4f && w >= -1e-4f && z >= -1e-4f) return true;
    }
    return false;
}

// ...across every road in the set, because the apron belongs to one of them and
// the ribbon running into it belongs to the other.
bool anyRoadCovers(const RoadSet& roads, glm::vec2 p) {
    for (int i = 0; i < roads.count(); ++i)
        if (coveredInPlan(roads.at(i).collVerts(), roads.at(i).collIndices(), p))
            return true;
    return false;
}

// Walk `n` metres of carriageway either side of the origin along `dir`, at three
// offsets across it, and report the first place nothing covers. Returns the
// number of uncovered probes and writes one of them to `firstGap`.
int probeForGaps(const RoadSet& roads, glm::vec2 dir, float lat, float reach,
                 glm::vec2& firstGap) {
    const glm::vec2 side(dir.y, -dir.x);
    int bad = 0;
    for (float t = -reach; t <= reach; t += 0.5f)
        for (int k = -1; k <= 1; ++k) {
            const glm::vec2 p = dir * t + side * (lat * static_cast<float>(k));
            if (anyRoadCovers(roads, p)) continue;
            if (bad == 0) firstGap = p;
            ++bad;
        }
    return bad;
}

// The ground as the terrain mesh sees it after a build: base noise plus the
// corridor's delta, which is exactly what a wheel would rest on.
float groundAfterCut(const fitzel::TerrainSettings& s,
                     const fitzel::TerrainEditField& edit, glm::vec2 p) {
    return terrainBaseHeight(s, p.x, p.y) + edit.sample(p.x, p.y);
}

} // namespace

int main(int argc, char** argv) {
    const fs::path shDir = (argc > 1) ? fs::path(argv[1])
                                      : fs::path("assets/shaders");

    // --- A context to own the materials in -----------------------------------
    // Declared before everything that holds GPU resources, so it is torn down
    // after all of them.
    std::unique_ptr<fitzel::Window> window;
    try {
        fitzel::WindowConfig cfg;
        cfg.width   = 64;
        cfg.height  = 64;
        cfg.title   = "roadcheck";
        cfg.vsync   = false;
        cfg.visible = false;
        window = std::make_unique<fitzel::Window>(cfg);
    } catch (const std::exception& e) {
        std::printf("[roadcheck] no GL context: %s\n", e.what()); return 2;
    }

    fitzel::Shader lit = fitzel::Shader::fromFiles(
        (shDir / "lit.vert").generic_string(), (shDir / "lit.frag").generic_string());
    fitzel::AssetDatabase assetDb{FITZEL_CONTENT_DIR};

    // Hilly ground, so "the corridor was graded" is a claim with something to
    // measure: over a flat plain a road that was never cut looks like one that was.
    fitzel::TerrainSettings ts;
    fitzel::TerrainStreamer streamer(ts, 1);
    fitzel::setTerrainPresent(true);

    RoadSet roads(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);

    // Two roads, well apart, running the same way: a main road and a service road.
    const std::vector<glm::vec2> ptsA = straightRun(-40.0f, -80.0f, 80.0f, 5);
    const std::vector<glm::vec2> ptsB = straightRun( 40.0f, -80.0f, 80.0f, 5);
    setRoad(roads.active(), "Main road", ptsA, 8.0f);
    const int iB = roads.add("Service road");
    setRoad(roads.at(iB), "Service road", ptsB, 4.0f);
    check(roads.count() == 2 && roads.selected() == iB, "two roads",
          "added road is selected, count=" + std::to_string(roads.count()));

    // --- 1) Every road grades its own corridor -------------------------------
    fitzel::TerrainEditField edit;
    glm::vec2 mn(0.0f), mx(0.0f);
    const bool built = roads.buildAll(edit, mn, mx);
    fitzel::setTerrainEditSnapshot(
        std::make_shared<const fitzel::TerrainEditField>(edit));
    roads.rebuildMeshes();
    check(built && !edit.deltas.empty(), "buildAll cut something",
          std::to_string(edit.deltas.size()) + " cells");

    // What each road cuts on its own, as the reference. The two run 80 m apart, so
    // their corridors share no cell: whatever buildAll wrote has to be exactly the
    // two of them side by side -- every cell, to the bit. That is the whole claim,
    // and it needs no tolerance to state.
    {
        fitzel::TerrainEditField solo[2];
        for (int i = 0; i < 2; ++i) {
            glm::vec2 a(0.0f), b(0.0f);
            roads.at(i).build(solo[i], a, b);
        }
        int missing = 0, differs = 0;
        for (int i = 0; i < 2; ++i)
            for (const auto& kv : solo[i].deltas) {
                const auto it = edit.deltas.find(kv.first);
                if (it == edit.deltas.end())            ++missing;
                else if (it->second != kv.second)       ++differs;
            }
        char msg[200];
        std::snprintf(msg, sizeof(msg),
                      "%zu + %zu cells alone, %zu together; %d missing, %d changed",
                      solo[0].deltas.size(), solo[1].deltas.size(),
                      edit.deltas.size(), missing, differs);
        check(!solo[0].deltas.empty() && !solo[1].deltas.empty() &&
                  missing == 0 && differs == 0 &&
                  edit.deltas.size() ==
                      solo[0].deltas.size() + solo[1].deltas.size(),
              "every road's corridor is in the field", msg);
    }

    // ...and the ground under each road really is under it: the graded corridor
    // sits a little BELOW the asphalt (the clearance the ribbon is lofted by, plus
    // the sub-cell bulge of the base noise that a delta on a one-metre grid cannot
    // flatten away) and never, anywhere, above it. Terrain through the carriageway
    // is what a road that was not graded looks like.
    for (int i = 0; i < roads.count(); ++i) {
        const RoadSystem& r = roads.at(i);
        float above = 0.0f, below = 0.0f, natural = 0.0f;
        int   samples = 0, missing = 0;
        for (float z = -70.0f; z <= 70.0f; z += 5.0f) {
            const glm::vec2 p(r.roadPts.front().x, z);
            float surf = 0.0f;
            if (!r.surfaceHeightAt(p, r.surfaceHalf(), surf)) { ++missing; continue; }
            const float d = groundAfterCut(ts, edit, p) - surf;
            above   = std::max(above,   d);
            below   = std::max(below,  -d);
            natural = std::max(natural,
                               std::fabs(terrainBaseHeight(ts, p.x, p.y) - surf));
            ++samples;
        }
        char msg[200];
        std::snprintf(msg, sizeof(msg),
                      "%s: %d samples, %d off the ribbon, %.3f m above / %.3f m "
                      "below the asphalt (uncut ground is %.2f m out)",
                      r.name.c_str(), samples, missing, above, below, natural);
        check(samples >= 20 && missing == 0 && above <= 0.01f && below < 1.5f,
              "nothing pokes through the road", msg);
    }

    // --- 2) Building again changes nothing -----------------------------------
    {
        fitzel::TerrainEditField again = edit;
        glm::vec2 a(0.0f), b(0.0f);
        roads.buildAll(again, a, b);
        bool same = again.deltas.size() == edit.deltas.size();
        float worst = 0.0f;
        if (same)
            for (const auto& kv : again.deltas) {
                const auto it = edit.deltas.find(kv.first);
                if (it == edit.deltas.end()) { same = false; break; }
                worst = std::max(worst, std::fabs(it->second - kv.second));
            }
        char msg[128];
        std::snprintf(msg, sizeof(msg), "%zu cells, worst drift %.6f m",
                      again.deltas.size(), worst);
        check(same && worst == 0.0f, "second Build is identical", msg);
    }

    // --- 3) Both roads are ground --------------------------------------------
    for (int i = 0; i < roads.count(); ++i) {
        const RoadSystem& r = roads.at(i);
        const glm::vec2 p(r.roadPts.front().x, 0.0f);
        float own = 0.0f, set = 0.0f;
        const bool a = r.surfaceHeightAt(p, r.surfaceHalf(), own);
        const bool b = roads.surfaceHeightAt(p, set, 1.0e9f);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "%s: road says %.3f, the set says %.3f",
                      r.name.c_str(), own, set);
        check(a && b && std::fabs(own - set) < 1e-3f, "the set answers for it", msg);
    }
    {
        // ...and a hidden road is not ground either: that is what the checkbox in
        // the road list means.
        RoadSystem& b = roads.at(1);
        b.enabled = false;
        float y = 0.0f;
        const bool hit = roads.surfaceHeightAt(glm::vec2(b.roadPts.front().x, 0.0f),
                                               y, 1.0e9f);
        b.enabled = true;
        check(!hit, "a hidden road is not ground", "query over it comes back empty");
    }

    // --- 4) Both roads survive the scene file --------------------------------
    {
        nlohmann::json j;
        roads.save(j);
        RoadSet other(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        other.load(j);
        bool ok = other.count() == roads.count();
        std::string detail = std::to_string(other.count()) + " roads back";
        for (int i = 0; ok && i < other.count(); ++i) {
            ok = other.at(i).name == roads.at(i).name &&
                 other.at(i).width == roads.at(i).width &&
                 other.at(i).roadPts.size() == roads.at(i).roadPts.size();
            if (!ok) detail += ", road " + std::to_string(i) + " came back wrong";
        }
        check(ok, "save/load keeps every road", detail);

        // A scene from before roads were plural: one object under "road".
        nlohmann::json legacy;
        legacy["road"] = j["roads"][1];
        RoadSet old(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        old.load(legacy);
        check(old.count() == 1 && old.at(0).name == roads.at(1).name,
              "an old single-road scene still loads",
              old.count() == 1 ? old.at(0).name : "count=" + std::to_string(old.count()));
    }

    // --- 5) Deleting a road does not destroy it ------------------------------
    {
        const int         id  = roads.idAt(1);
        const RoadSystem* was = &roads.at(1);
        const std::size_t pts = roads.at(1).roadPts.size();
        const bool gone = roads.remove(1);
        const bool one  = roads.count() == 1;
        roads.setAlive(id, true);          // ...what Ctrl+Z does
        const bool back = roads.count() == 2 && &roads.at(1) == was &&
                          roads.at(1).roadPts.size() == pts;
        check(gone && one && back, "delete + undo is the same object",
              back ? "same RoadSystem, points intact" : "the road came back changed");
    }
    {
        // The last road cannot go: everything downstream is written against "the
        // road being edited" and would have to ask whether there is one.
        RoadSet solo(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        check(!solo.remove(0) && solo.count() == 1, "the last road stays",
              "remove refused, count=" + std::to_string(solo.count()));
    }

    // --- 6) Nothing is mowed between two roads -------------------------------
    {
        const std::vector<glm::vec2> cls = roads.centerlines();
        int breaks = 0;
        for (const glm::vec2& p : cls) if (isLineBreak(p)) ++breaks;
        // Halfway between the two carriageways, 40 m from either: a phantom
        // segment joining road A's end to road B's start would run right through
        // here and report a distance of nothing.
        const float d2 = roadDistanceSq(cls, 0.0f, 0.0f);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "%d break(s), midpoint is %.1f m from any road",
                      breaks, std::sqrt(d2));
        check(breaks == 1 && d2 > 30.0f * 30.0f, "the gap between roads is not road",
              msg);
    }

    // --- 7) The ground query does not answer with the flyover ----------------
    // Its own case because it is its own claim, and one the junctions lean on:
    // the documented way to refuse a junction is to lift one branch, which makes
    // two-road over/unders something authors are actively told to build.
    {
        RoadSet rs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        setRoad(rs.active(), "Under", straightRun(0.0f, -60.0f, 60.0f, 5), 8.0f);
        const int ib = rs.add("Over");
        setRoad(rs.at(ib), "Over", acrossRun(0.0f, -60.0f, 60.0f, 5), 8.0f);
        rs.at(ib).setLift(2, 8.0f);                 // a deck two storeys up
        fitzel::TerrainEditField e;
        glm::vec2 a(0.0f), b(0.0f);
        rs.buildAll(e, a, b);
        // On the lower carriageway, three metres off the flyover's centreline:
        // both surfaces are in range, and the nearer one is the one being driven.
        float low = 0.0f, set = 0.0f;
        const bool l = rs.at(0).surfaceHeightAt(glm::vec2(0.0f, 3.0f),
                                                rs.at(0).surfaceHalf(), low);
        const bool s = rs.surfaceHeightAt(glm::vec2(0.0f, 3.0f), set, 1.0e9f);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "under is %.2f, the set says %.2f", low, set);
        check(l && s && std::fabs(low - set) < 0.05f,
              "the set answers with the road you are on", msg);
    }

    // --- 8..15) Junctions -----------------------------------------------------
    // Each case builds its own RoadSet and its own edit field, so a junction
    // scene cannot disturb the checks above or the next one along.
    auto crossScene = [&](RoadSet& rs, float liftB) {
        setRoad(rs.active(), "North-south", straightRun(0.0f, -60.0f, 60.0f, 5), 8.0f);
        const int ib = rs.add("East-west");
        setRoad(rs.at(ib), "East-west", acrossRun(0.0f, -60.0f, 60.0f, 5), 8.0f);
        if (liftB != 0.0f) rs.at(ib).setLift(2, liftB);
    };

    {
        RoadSet rs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        crossScene(rs, 0.0f);
        fitzel::TerrainEditField e;
        glm::vec2 a(0.0f), b(0.0f);
        rs.buildAll(e, a, b);

        // 8) One meeting, one crossing.
        const std::vector<roadjunction::Crossing>& js = rs.junctions();
        char msg[192];
        std::snprintf(msg, sizeof(msg), "%zu crossing(s), %zu-sided apron", js.size(),
                      js.empty() ? std::size_t(0) : js[0].plate.size());
        check(js.size() == 1 && glm::length(js[0].at) < 1.0f &&
                  js[0].plate.size() >= 3 && !js[0].tee,
              "two roads meet once", msg);

        // 9) ...at one height, and only there. Each road is asked on its OWN
        //    carriageway a few metres off the other's centreline, so the answer is
        //    that road's ribbon rather than whichever happens to be nearer.
        float ya = 0.0f, yb = 0.0f;
        const bool ga = rs.at(0).surfaceHeightAt(glm::vec2(0.0f, 3.0f),
                                                 rs.at(0).surfaceHalf(), ya);
        const bool gb = rs.at(1).surfaceHeightAt(glm::vec2(3.0f, 0.0f),
                                                 rs.at(1).surfaceHalf(), yb);
        std::snprintf(msg, sizeof(msg), "%.3f vs %.3f, %.0f mm apart", ya, yb,
                      std::fabs(ya - yb) * 1000.0f);
        check(ga && gb && std::fabs(ya - yb) < 0.05f, "both branches meet in height",
              msg);

        // ...and the same road built alone is unchanged well outside the ramp.
        {
            RoadSet solo(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
            setRoad(solo.active(), "North-south",
                    straightRun(0.0f, -60.0f, 60.0f, 5), 8.0f);
            fitzel::TerrainEditField se;
            glm::vec2 sa(0.0f), sb(0.0f);
            solo.buildAll(se, sa, sb);
            const glm::vec2 far(0.0f, -55.0f);   // 55 m out, past 3x the 18 m blend
            float withJ = 0.0f, alone = 0.0f;
            const bool p = rs.at(0).surfaceHeightAt(far, rs.at(0).surfaceHalf(), withJ);
            const bool q = solo.at(0).surfaceHeightAt(far, solo.at(0).surfaceHalf(),
                                                      alone);
            std::snprintf(msg, sizeof(msg), "%.3f with the junction, %.3f without",
                          withJ, alone);
            check(p && q && std::fabs(withJ - alone) < 0.01f,
                  "the pull stays local", msg);
        }

        // 13) Building again changes nothing, junction and all. The property the
        //     two-pass build is most likely to have broken.
        {
            fitzel::TerrainEditField again = e;
            glm::vec2 x(0.0f), y(0.0f);
            rs.buildAll(again, x, y);
            bool same = again.deltas.size() == e.deltas.size();
            float worst = 0.0f;
            if (same)
                for (const auto& kv : again.deltas) {
                    const auto it = e.deltas.find(kv.first);
                    if (it == e.deltas.end()) { same = false; break; }
                    worst = std::max(worst, std::fabs(it->second - kv.second));
                }
            std::snprintf(msg, sizeof(msg), "%zu cells, worst drift %.6f m",
                          again.deltas.size(), worst);
            check(same && worst == 0.0f, "a second Build over a junction is identical",
                  msg);
        }

        // 14) The apron is drawn AND collided -- one mesh, and its triangles are
        //     in the array Play hands to the physics world.
        {
            const RoadSystem& owner = rs.at(0);   // the lower-indexed road owns it
            bool onIt = false;
            for (const glm::vec3& v : owner.collVerts())
                if (glm::length(glm::vec2(v.x, v.z)) < 12.0f &&
                    std::fabs(v.y - js[0].y) < 0.3f) { onIt = true; break; }
            std::snprintf(msg, sizeof(msg), "apron mesh %s, %zu collider verts",
                          owner.hasJunctions() ? "built" : "MISSING",
                          owner.collVerts().size());
            check(owner.hasJunctions() && onIt, "the apron is ground too", msg);

            // ...and the right way up. The apron is one flat polygon fanned from
            // its centroid, so a reversed winding is invisible rather than wrong
            // -- back-face culled from above, and lit from underneath if it were
            // not. Reproduce the first triangle build() emits and look at its
            // normal, which is the only way to catch it without a screenshot.
            glm::vec2 c(0.0f);
            for (const glm::vec2& p : js[0].plate) c += p;
            c /= static_cast<float>(js[0].plate.size());
            const glm::vec3 t0(c.x, 0.0f, c.y);
            const glm::vec3 t1(js[0].plate[0].x, 0.0f, js[0].plate[0].y);
            const glm::vec3 t2(js[0].plate[1].x, 0.0f, js[0].plate[1].y);
            const float up = glm::cross(t1 - t0, t2 - t0).y;
            std::snprintf(msg, sizeof(msg), "first triangle's normal.y = %+.2f", up);
            check(up > 0.0f, "the apron faces up", msg);
        }

        // 14b) ...with no daylight between the two. Both carriageways are walked
        //      right through the crossing at three offsets across, and every
        //      probe has to land on asphalt -- ribbon or apron, either will do.
        {
            glm::vec2 gap(0.0f);
            const int a = probeForGaps(rs, glm::vec2(0.0f, 1.0f), 3.0f, 25.0f, gap);
            glm::vec2 gap2(0.0f);
            const int b = probeForGaps(rs, glm::vec2(1.0f, 0.0f), 3.0f, 25.0f, gap2);
            if (a == 0 && b > 0) gap = gap2;
            std::snprintf(msg, sizeof(msg),
                          "%d of ~300 probes uncovered%s", a + b,
                          (a + b) ? "" : " -- the joint is closed");
            if (a + b)
                std::snprintf(msg, sizeof(msg),
                              "%d probes uncovered, first at %.1f, %.1f", a + b,
                              gap.x, gap.y);
            check(a + b == 0, "no gap where the ribbon meets the apron", msg);
        }

        // 15) A scene load re-derives it, without a Build.
        {
            nlohmann::json j;
            rs.save(j);
            RoadSet back(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
            back.load(j);
            back.rebuildMeshes();
            std::snprintf(msg, sizeof(msg), "%zu crossing(s) after the load",
                          back.junctions().size());
            check(back.junctions().size() == js.size(),
                  "a reloaded scene still has its junctions", msg);
        }
    }

    // 10) The escape hatch: lift one branch past the clearance and it is an
    //     over/under again, exactly as it was before junctions existed.
    {
        RoadSet rs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        crossScene(rs, rs.active().junctionStyle.clearance + 3.0f);
        fitzel::TerrainEditField e;
        glm::vec2 a(0.0f), b(0.0f);
        rs.buildAll(e, a, b);
        float low = 0.0f, high = 0.0f;
        rs.at(0).surfaceHeightAt(glm::vec2(0.0f, 3.0f), rs.at(0).surfaceHalf(), low);
        rs.at(1).surfaceHeightAt(glm::vec2(3.0f, 0.0f), rs.at(1).surfaceHalf(), high);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "%zu crossing(s), %.1f m apart",
                      rs.junctions().size(), high - low);
        check(rs.junctions().empty() &&
                  high - low >= rs.at(0).junctionStyle.clearance,
              "a lifted branch is still an over/under", msg);
    }

    // 11) A ring does not meet itself at its own seam -- and a figure-of-eight
    //     does meet itself, exactly once, on one road.
    {
        RoadSet oval(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        setRoad(oval.active(), "Oval",
                {{-40.0f, -30.0f}, {-40.0f, 30.0f}, {40.0f, 30.0f}, {40.0f, -30.0f}},
                8.0f);
        oval.active().closed = true;
        fitzel::TerrainEditField oe;
        glm::vec2 a(0.0f), b(0.0f);
        oval.buildAll(oe, a, b);
        check(oval.junctions().empty(), "a ring has no junction at its seam",
              std::to_string(oval.junctions().size()) + " crossing(s)");

        RoadSet eight(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        setRoad(eight.active(), "Figure of eight",
                {{-40.0f, -30.0f}, {-40.0f, 30.0f}, {40.0f, -30.0f}, {40.0f, 30.0f}},
                8.0f);
        eight.active().closed = true;
        fitzel::TerrainEditField ee;
        eight.buildAll(ee, a, b);
        const std::vector<roadjunction::Crossing>& js = eight.junctions();
        char msg[160];
        std::snprintf(msg, sizeof(msg), "%zu crossing(s), roads %d and %d", js.size(),
                      js.empty() ? -1 : js[0].roadA, js.empty() ? -1 : js[0].roadB);
        check(js.size() == 1 && js[0].roadA == js[0].roadB && js[0].roadA == 0,
              "a figure-of-eight meets itself once", msg);

        // The self-crossing has to close its joint too, and it is the harder
        // case by some way: the road is cut twice by ONE apron, at two different
        // headings, on a curve, and at an oblique angle -- so the arc length the
        // cut was measured in runs longer than the straight the apron was cut
        // from. Probed across the full carriageway, not just down the middle:
        // the corner of a quad is where an apron runs out first.
        if (!js.empty()) {
            eight.rebuildMeshes();
            const RoadSystem& r = eight.at(0);
            const std::vector<glm::vec2>& cl = r.centerline();
            const float lat = r.width * 0.5f - 0.2f;   // just inside the edge
            int bad = 0;
            glm::vec2 gap(0.0f);
            // Probed BETWEEN two samples, not at one: a point on a sample sits
            // on the seam between two quads, where being covered by neither is
            // the one thing a whole-quad hole cannot be. Halfway along is inside
            // exactly one quad, so a dropped one shows up as nothing at all.
            for (std::size_t i = 1; i + 2 < cl.size(); ++i) {
                const glm::vec2 mid = 0.5f * (cl[i] + cl[i + 1]);
                if (glm::distance(mid, js[0].at) > 20.0f) continue;
                glm::vec2 fwd = cl[i + 1] - cl[i];
                if (glm::length(fwd) < 1e-4f) continue;
                fwd = glm::normalize(fwd);
                const glm::vec2 side(fwd.y, -fwd.x);
                for (int k = -1; k <= 1; ++k) {
                    const glm::vec2 p = mid + side * (lat * static_cast<float>(k));
                    if (anyRoadCovers(eight, p)) continue;
                    if (bad == 0) gap = p;
                    ++bad;
                }
            }
            if (bad)
                std::snprintf(msg, sizeof(msg), "%d uncovered, first at %.1f, %.1f",
                              bad, gap.x, gap.y);
            else
                std::snprintf(msg, sizeof(msg),
                              "the whole carriageway is covered through the crossing");
            check(bad == 0, "the self-crossing has no gap either", msg);
        }
    }

    // 12) Alongside is not a junction; head-on is.
    {
        RoadSet para(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        setRoad(para.active(), "Main", straightRun(0.0f, -60.0f, 60.0f, 5), 8.0f);
        const int ib = para.add("Slip");
        // Four metres off the main road's centreline -- INSIDE the carriageway
        // plus its margin, so only the angle can refuse it -- and stopping there.
        setRoad(para.at(ib), "Slip", straightRun(4.0f, -60.0f, 0.0f, 4), 4.0f);
        fitzel::TerrainEditField pe;
        glm::vec2 a(0.0f), b(0.0f);
        para.buildAll(pe, a, b);
        check(para.junctions().empty(), "a road ending alongside is not a junction",
              std::to_string(para.junctions().size()) + " crossing(s)");

        RoadSet tee(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        setRoad(tee.active(), "Main", straightRun(0.0f, -60.0f, 60.0f, 5), 8.0f);
        const int it = tee.add("Side");
        setRoad(tee.at(it), "Side", acrossRun(0.0f, -60.0f, 0.0f, 4), 6.0f);
        fitzel::TerrainEditField te;
        tee.buildAll(te, a, b);
        const std::vector<roadjunction::Crossing>& js = tee.junctions();
        char msg[160];
        std::snprintf(msg, sizeof(msg), "%zu crossing(s), tee=%d", js.size(),
                      js.empty() ? -1 : static_cast<int>(js[0].tee));
        check(js.size() == 1 && js[0].tee, "a road ending head-on is a T", msg);
    }

    // --- 16) A GENERATED circuit survives being built --------------------------
    // levelcheck measures the generator against plain data and has no GL, so it
    // can say the description is sound and nothing about what RoadSystem makes of
    // it. This is the other half, and it is here rather than there because the
    // context and the terrain field are already open: a whole generated circuit,
    // put into a real road, cut into real ground, twice.
    //
    // The figure of eight with a flyover on purpose -- it is the shape with a
    // bridge, a lift and a self-crossing all on one lap, which is the most the
    // two-pass build is ever asked to keep straight.
    {
        levelgen::Params gp;
        gp.seed  = 5;
        gp.shape = levelgen::Shape::Eight;
        gp.length = 2400.0f;
        const levelgen::Level lvl = levelgen::generate(
            gp, [](const fitzel::TerrainSettings& s, float x, float z) {
                return terrainBaseHeight(s, x, z);
            });

        RoadSet gen(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        RoadSystem& gr = gen.at(0);
        gr.name = "Circuit";
        gr.width = lvl.track.width;
        gr.grade = lvl.track.grade;
        gr.shoulder = lvl.track.shoulder;
        gr.edgeWidth = lvl.track.edgeWidth;
        gr.edgeAngle = lvl.track.edgeAngle;
        RoadSystem::Shape sh;
        sh.points = lvl.track.points;
        sh.lifts  = lvl.track.lift;
        sh.banks  = lvl.track.bank;
        sh.closed = true;
        for (const levelgen::Span& b : lvl.track.bridges) sh.bridges.push_back({b.a, b.b});
        for (const levelgen::Span& t : lvl.track.tunnels) sh.tunnels.push_back({t.a, t.b});
        sh.loops = lvl.track.loops;
        sh.label = "Circuit";
        gr.setShape(sh);

        fitzel::TerrainEditField ge;
        glm::vec2 a(0.0f), b(0.0f);
        const bool builtIt = gen.buildAll(ge, a, b);
        char msg[192];
        std::snprintf(msg, sizeof(msg), "%zu points, %zu cells, %d ribbon verts",
                      lvl.track.points.size(), ge.deltas.size(), gr.verts());
        check(builtIt && gr.built() && !ge.deltas.empty(),
              "a generated circuit builds", msg);

        // ...and building it again is identical. The generated shape is the one
        // most likely to break that, and levelcheck cannot see it at all.
        {
            fitzel::TerrainEditField again = ge;
            gen.buildAll(again, a, b);
            bool same = again.deltas.size() == ge.deltas.size();
            float worst = 0.0f;
            if (same)
                for (const auto& kv : again.deltas) {
                    const auto it = ge.deltas.find(kv.first);
                    if (it == ge.deltas.end()) { same = false; break; }
                    worst = std::max(worst, std::fabs(it->second - kv.second));
                }
            std::snprintf(msg, sizeof(msg), "%zu cells, worst drift %.6f m",
                          again.deltas.size(), worst);
            check(same && worst == 0.0f,
                  "a second Build of a generated circuit is identical", msg);
        }

        // The lifted branch must be an over/under, not a junction: the generator
        // asked for a flyover, and roadjunction is what decides whether it got
        // one. Nothing else in either harness closes that loop.
        std::snprintf(msg, sizeof(msg), "%zu junction(s) found, %zu bridge(s) asked for",
                      gen.junctions().size(), lvl.track.bridges.size());
        check(gen.junctions().empty(), "a generated flyover stays an over/under", msg);

        // ...and the ground query answers on the circuit, everywhere along it.
        int off = 0;
        for (std::size_t i = 0; i < gr.centerline().size(); i += 7) {
            float y = 0.0f;
            if (!gen.surfaceHeightAt(gr.centerline()[i], y, 1.0e9f)) ++off;
        }
        std::snprintf(msg, sizeof(msg), "%d of %zu stations off the road", off,
                      gr.centerline().size() / 7);
        check(off == 0, "every station of a generated circuit is ground", msg);
    }

    // The junction sheet a pack ships is found by name, the way the normal map
    // is. Cheap to get wrong and silent when it is: the apron just keeps wearing
    // the carriageway's asphalt and nobody knows the sheet was there.
    {
        const std::string got = roads.at(0).crossingFor("roads_basic.png");
        check(got == "roads_basic_crossing.png",
              "the junction sheet follows its surface",
              got.empty() ? "nothing found for roads_basic.png" : got);
    }

    // --- 17) A town lays its streets as roads, and they meet ------------------
    // The town generator (CitySystem / CityPlan) hands its grid to the road set
    // as ordinary roads. Everything a hand-drawn road gets has to follow from
    // that: every grid node a junction, a re-lay replacing exactly the town's own
    // roads, a river crossing carried on a bridge, and buildings derived.
    {
        RoadSet trs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        CitySystem towns;
        towns.groundAt = [&streamer](float x, float z) { return streamer.heightAt(x, z); };
        towns.roadLines = [&trs] {
            std::vector<cityplan::RoadLine> out;
            for (const RoadSystem* r : trs)
                if (r->centerline().size() >= 2)
                    out.push_back({r->centerline(), r->surfaceHalf()});
            return out;
        };
        cityplan::Rule rule;
        rule.grid.center  = {0.0f, 600.0f};
        rule.grid.sizeX   = 300.0f; rule.grid.sizeZ = 225.0f;
        rule.grid.blockX  = 100.0f; rule.grid.blockZ = 75.0f;   // 3 x 3 blocks
        rule.grid.organic = 0.0f;
        rule.grid.avenueEvery = 0;
        const int ti = towns.add(rule);
        const CitySystem::Laid laid = towns.layStreets(ti, trs);
        const int townId = towns.towns[0].id;
        check(laid.added.size() == 8 && trs.count() == 9 &&
              towns.streetCount(townId, trs) == 8 && towns.consumeBuildRequest(),
              "a 3x3 town lays 8 streets beside the empty road",
              std::to_string(laid.added.size()) + " added, " +
                  std::to_string(trs.count()) + " living");

        fitzel::TerrainEditField te;
        glm::vec2 a(0.0f), b(0.0f);
        trs.buildAll(te, a, b);
        check(trs.junctions().size() == 16, "every grid node is a junction",
              std::to_string(trs.junctions().size()) + " junctions (want 16)");

        const CitySystem::Laid again = towns.layStreets(ti, trs);
        check(again.removed.size() == 8 && again.added.size() == 8 && trs.count() == 9 &&
              towns.streetCount(townId, trs) == 8,
              "re-laying replaces exactly the town's own roads", "");
        // Undo of that re-lay, the way CityCmd does it.
        for (int id : again.removed) trs.setAlive(id, true);
        for (int id : again.added)   trs.setAlive(id, false);
        check(trs.count() == 9 && towns.streetCount(townId, trs) == 8,
              "a re-lay flips back without losing a road", "");

        // A river across the town, clear of every grid line: every street that
        // crosses it gets its bridge, and nothing is built in it.
        towns.isWater = [](float x, float) { return std::abs(x) < 9.0f; };
        const CitySystem::Laid wet = towns.layStreets(ti, trs);
        int spans = 0;
        for (const RoadSystem* r : trs)
            if (r->cityId == townId) spans += static_cast<int>(r->bridges.size());
        check(wet.bridges == 4 && spans == 4, "the four streets over the river get bridges",
              std::to_string(wet.bridges) + " reported, " + std::to_string(spans) + " specs");
        trs.buildAll(te, a, b);
        std::vector<MaterialDef> mats;
        towns.update(mats);
        const cityplan::Town& built = towns.built()[0].town;
        bool dry = true;
        for (const cityplan::Placed& p : built.placed) dry &= std::abs(p.pos.x) > 9.0f;
        check(built.stats.built > 0 && dry && !towns.built()[0].meshes.empty(),
              "the town builds and keeps out of the river",
              std::to_string(built.stats.built) + " buildings, " +
                  std::to_string(built.stats.skippedWater) + " lots in the water");

        std::vector<int> added;
        const std::vector<int> gone = towns.removeStreets(townId, trs, &added);
        check(gone.size() == 8 && added.empty() && trs.count() == 1,
              "deleting the town's streets leaves the hand-drawn road",
              std::to_string(gone.size()) + " removed, " + std::to_string(added.size()) +
                  " placeholders, " + std::to_string(trs.count()) + " living");
    }

    // --- 18) Re-laying a town gives the old corridors back --------------------
    // A road writes its corridor as an absolute height, so a street that leaves
    // the scene would otherwise stay behind as a graded trench beside the new
    // one. Probed on a street line far from every new one: graded after the
    // first lay, natural ground (or exactly what a river still owns there)
    // after the town moved -- and the other way round after an undo.
    {
        RoadSet trs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        CitySystem towns;
        cityplan::Rule rule;
        rule.grid.center  = {0.0f, 600.0f};
        rule.grid.sizeX   = 300.0f; rule.grid.sizeZ = 225.0f;
        rule.grid.blockX  = 100.0f; rule.grid.blockZ = 75.0f;
        rule.grid.organic = 0.0f;
        rule.grid.avenueEvery = 0;
        const int ti = towns.add(rule);
        fitzel::TerrainEditField te;
        glm::vec2 a(0.0f), b(0.0f);
        towns.layStreets(ti, trs);
        towns.consumeBuildRequest();
        trs.buildAll(te, a, b);
        // The street along Z at x = -150, halfway between two cross streets.
        const std::int64_t oldKey = fitzel::TerrainEditField::cellKey(
            static_cast<int>(std::lround(-150.0f / te.cell)),
            static_cast<int>(std::lround(600.0f / te.cell)));
        const std::int64_t newKey = fitzel::TerrainEditField::cellKey(
            static_cast<int>(std::lround(-110.0f / te.cell)),
            static_cast<int>(std::lround(600.0f / te.cell)));
        const bool gradedBefore = te.deltas.count(oldKey) > 0;

        towns.towns[0].grid.center.x += 40.0f;   // every Z street moves 40 m east
        const CitySystem::Laid moved = towns.layStreets(ti, trs);
        auto river = [&](std::int64_t k) { return k == oldKey ? 0.25f : 0.0f; };
        glm::vec2 mn(0.0f), mx(0.0f);
        const bool released = towns.releaseRetired(trs, te, nullptr, mn, mx);
        trs.buildAll(te, a, b);
        check(gradedBefore && released && te.deltas.count(oldKey) == 0 &&
              te.deltas.count(newKey) > 0,
              "re-laying a town gives the old street's corridor back",
              std::string(gradedBefore ? "" : "old street never graded; ") +
                  (te.deltas.count(oldKey) ? "old corridor still graded" : "old ground back"));

        // Undo that re-lay the way CityCmd does: the old streets return and are
        // re-cut, the new ones retire -- and a river's own cut is kept.
        for (int id : moved.removed) trs.setAlive(id, true);
        for (int id : moved.added)   trs.setAlive(id, false);
        towns.retire(moved.added);
        towns.releaseRetired(trs, te, river, mn, mx);
        trs.buildAll(te, a, b);
        check(te.deltas.count(oldKey) > 0 && te.deltas.count(newKey) == 0,
              "undoing it gives the new corridor back and re-cuts the old", "");
        // What a river still owns in a released cell stays: retire the old
        // streets again, this time with the river's bed under the probe.
        std::vector<int> back;
        for (int i = 0; i < trs.count(); ++i)
            if (trs.at(i).cityId == towns.towns[0].id) back.push_back(trs.idAt(i));
        for (int id : back) trs.setAlive(id, false);
        towns.retire(back);
        towns.releaseRetired(trs, te, river, mn, mx);
        const auto it = te.deltas.find(oldKey);
        check(it != te.deltas.end() && std::fabs(it->second - 0.25f) < 1e-5f,
              "a released cell keeps what the river cut there", "");
    }

    // --- 19) One look for every road --------------------------------------------
    // "Same look on all roads" copies surface, tiling, glow and wetness across
    // the set by name -- and a town's re-laid streets inherit the look of the
    // streets they replace, or the button would be undone by the next re-lay.
    {
        RoadSet lrs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        RoadSystem& src = lrs.active();
        const int other = lrs.add("Other");
        RoadSystem& dst = lrs.at(other);
        if (src.texFiles.size() > 1) {
            src.setSurface(src.texFiles[1]);
            src.texSel = 1;
        }
        src.texTile = 13.0f;
        src.wetness = 0.7f;
        src.emissionStrength = 2.0f;
        src.emission = glm::vec3(0.1f, 0.9f, 0.4f);
        dst.copyLookFrom(src);
        const auto name = [](const RoadSystem& r) {
            return (r.texSel >= 0 && r.texSel < static_cast<int>(r.texFiles.size()))
                       ? r.texFiles[r.texSel] : std::string();
        };
        check(name(dst) == name(src) && dst.texTile == 13.0f && dst.wetness == 0.7f &&
              dst.emissionStrength == 2.0f && dst.emission == src.emission,
              "a road takes over another's whole look", name(dst));
        // The partner normal map is a normal map: the picker's list holds every
        // image, the colour map too, and "asphalt_04_diff_4k" sorts first.
        const std::string partner = src.normalFor("asphalt_04_diff_4k.jpg");
        check(partner == "asphalt_04_nor_gl_4k.png", "a surface's normal map is not its colour map",
              partner.empty() ? std::string("none found") : partner);
        // ...and it is flat on average. The pack's 16-bit PNG went through the
        // sRGB curve (it averages 0.73) and read raw it tilted every road ~30
        // degrees along its UVs: east-west streets dark, north-south ones and the
        // world-space junction plates pale. The loader decodes it (Texture.cpp).
        if (const auto nt = fitzel::Texture::fromFile(std::string(FITZEL_TEXTURE_DIR) +
                                                      "/asphalt_04_nor_gl_4k.png");
            nt.isValid() && nt.width() >= 64) {
            const int level = static_cast<int>(std::log2(nt.width() / 64));
            std::vector<unsigned char> px(64 * 64 * 4);
            fitzel::rhi::device().readTexture(nt.id(), level, 0, fitzel::rhi::Format::RGBA8,
                                              px.data());
            double r = 0.0, g = 0.0;
            for (std::size_t i = 0; i < px.size(); i += 4) { r += px[i]; g += px[i + 1]; }
            r /= 64.0 * 64.0 * 255.0;
            g /= 64.0 * 64.0 * 255.0;
            char buf[160];
            std::snprintf(buf, sizeof buf, "mean %.3f %.3f (flat is 0.5, through the curve 0.73)", r, g);
            check(std::fabs(r - 0.5) < 0.05 && std::fabs(g - 0.5) < 0.05,
                  "an sRGB-written normal map is read flat", buf);
        }

        CitySystem towns;
        cityplan::Rule rule;
        rule.grid.center = {0.0f, -600.0f};
        rule.grid.sizeX = 200.0f; rule.grid.sizeZ = 150.0f;
        rule.grid.blockX = 100.0f; rule.grid.blockZ = 75.0f;
        rule.grid.organic = 0.0f;
        const int ti = towns.add(rule);
        towns.layStreets(ti, lrs);
        for (RoadSystem* r : lrs) r->copyLookFrom(src);
        towns.towns[0].grid.center.x += 30.0f;
        towns.layStreets(ti, lrs);
        bool kept = towns.streetCount(towns.towns[0].id, lrs) > 0;
        for (const RoadSystem* r : lrs)
            if (r->cityId == towns.towns[0].id)
                kept &= r->texTile == 13.0f && r->wetness == 0.7f && name(*r) == name(src);
        check(kept, "re-laid streets keep the look the old ones had", "");
    }

    // --- A level bed beside the road (RoadSystem::bed) -------------------------
    // What a town's pavement stands on: the ground graded to the road's height
    // for `bed` metres beyond the edge, and only then eased back. Graded like the
    // carriageway, it sits a hair BELOW the road (kRoadClear plus the base's
    // bulge between nodes), which is what a slab a kerb above the road wants:
    // nothing of the ground may rise through it. Without a bed, the same
    // offsets are the shoulder's blend back to the hills, and they do.
    {
        auto across = [&](float bed, float& highest, float& lowest) {
            RoadSet rs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
            RoadSystem& r = rs.active();
            setRoad(r, "Bedded", straightRun(300.0f, -120.0f, 120.0f, 5), 7.0f);
            r.edgeWidth = 0.0f;
            r.shoulder  = 2.5f;
            r.bed       = bed;
            fitzel::TerrainEditField e;
            glm::vec2 a, b;
            rs.buildAll(e, a, b);
            const float half = r.surfaceHalf();
            highest = -1e9f;
            lowest  = 1e9f;
            for (float z = -80.0f; z <= 80.0f; z += 4.0f) {
                float roadY = 0.0f;
                if (!rs.surfaceHeightAt({300.0f, z}, roadY, 1e9f)) continue;
                for (float off : {half + 0.5f, half + 1.5f, half + 2.5f})
                    for (int s = -1; s <= 1; s += 2) {
                        const float g = groundAfterCut(ts, e, {300.0f + s * off, z});
                        highest = std::max(highest, g - roadY);
                        lowest  = std::min(lowest, g - roadY);
                    }
            }
        };
        float bedHi = 0.0f, bedLo = 0.0f, bareHi = 0.0f, bareLo = 0.0f;
        across(3.5f, bedHi, bedLo);
        across(0.0f, bareHi, bareLo);
        char buf[200];
        std::snprintf(buf, sizeof buf, "within 3 m of the edge the ground is %.2f..%.2f m from the "
                      "road with a bed, %.2f..%.2f m without", bedLo, bedHi, bareLo, bareHi);
        check(bedHi < 0.1f && bedLo > -1.5f && bareHi > 0.12f,
              "a bed keeps the ground under a pavement's slabs", buf);
    }

    // --- The section's shape across (RoadSystem::crown, edgeDrop, lines) --------
    // A crowned road stands its middle up by crown% of the half width over its
    // edges, the height query says so, and the rolled edge ends below the
    // ground beside the road rather than over it -- the gap a low camera saw.
    {
        RoadSet rs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        RoadSystem& r = rs.active();
        setRoad(r, "Crowned", straightRun(600.0f, -120.0f, 120.0f, 5), 7.0f);
        r.edgeWidth = 0.0f;
        r.shoulder  = 2.5f;
        r.crown     = 2.5f;
        r.edgeDrop  = 0.3f;
        r.lines     = RoadSystem::kLineCentre | RoadSystem::kLineEdges;
        r.dash      = 3.0f;
        fitzel::TerrainEditField e;
        glm::vec2 a, b;
        rs.buildAll(e, a, b);
        float yc = 0.0f, ye = 0.0f;
        const bool got = r.surfaceHeightAt({600.0f, 0.0f}, 3.5f, yc) &&
                         r.surfaceHeightAt({603.4f, 0.0f}, 3.5f, ye);
        const float want = 0.025f * 3.5f * (1.0f - (3.4f / 3.5f) * (3.4f / 3.5f));
        char buf[200];
        std::snprintf(buf, sizeof buf, "middle %.3f m over the point 3.4 m out (want %.3f)",
                      yc - ye, 0.025f * 3.5f - want);
        check(got && std::abs((yc - ye) - (0.025f * 3.5f - want)) < 0.01f,
              "a crowned road stands its middle up", buf);
        // The ribbon's vertices past the carriageway: the rolled edge, below ground.
        float worst = -1e9f;
        int past = 0;
        for (const glm::vec3& v : r.collVerts()) {
            if (std::abs(v.x - 600.0f) < 3.5f + 0.1f || std::abs(v.z) > 100.0f) continue;
            worst = std::max(worst, v.y - groundAfterCut(ts, e, {v.x, v.z}));
            ++past;
        }
        std::snprintf(buf, sizeof buf, "%d edge vertices, the highest %.2f m %s the ground", past,
                      std::abs(worst), worst > 0.0f ? "over" : "under");
        check(past > 0 && worst < -0.05f, "the road's edge rolls down into the ground", buf);
        const bool painted = r.hasLines();
        r.lines = 0;
        r.rebuildMesh();
        check(painted && !r.hasLines(), "painted lines when asked, none when not", "");
        // The setts: there when asked (and the texture is on this machine).
        r.setts = 0.24f;
        r.rebuildMesh();
        const bool setts = r.hasSetts();
        r.setts = 0.0f;
        r.rebuildMesh();
        check(setts && !r.hasSetts(), "setts along the edges when asked, none when not",
              "needs content/textures/setts_01_* (tools/gen-ground-textures.py)");
    }

    // --- A neighbour's shoulder never covers a road -----------------------------
    // Every road grades its whole corridor, the shoulder's blend back to the hills
    // included, and a later road's corridor overwrote an earlier one's. A road
    // drawn by hand a few metres beside a town street eased the ground back up to
    // the natural terrain right across the street's carriageway, and the hill came
    // up through the asphalt. The street is built first here, as a town's are.
    {
        RoadSet rs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        RoadSystem& street = rs.active();
        setRoad(street, "Street", straightRun(-300.0f, -120.0f, 120.0f, 5), 6.0f);
        street.edgeWidth = 0.0f;
        street.shoulder  = 2.5f;
        street.bed       = 3.5f;
        const int iLane = rs.add("Lane");
        RoadSystem& lane = rs.at(iLane);
        setRoad(lane, "Lane", straightRun(-300.0f + 9.0f, -120.0f, 120.0f, 5), 2.0f);
        lane.edgeWidth = 0.0f;
        lane.shoulder  = 12.0f;
        fitzel::TerrainEditField e;
        glm::vec2 a, b;
        rs.buildAll(e, a, b);
        const float half = street.surfaceHalf();
        float highest = -1e9f;
        int   n = 0;
        for (float z = -80.0f; z <= 80.0f; z += 2.0f)
            for (float off = -(half + 3.0f); off <= half + 3.0f; off += 0.5f) {
                const glm::vec2 p(-300.0f + off, z);
                float roadY = 0.0f;
                if (!street.surfaceHeightAt({-300.0f, z}, half, roadY)) continue;
                highest = std::max(highest, groundAfterCut(ts, e, p) - roadY);
                ++n;
            }
        char buf[160];
        std::snprintf(buf, sizeof buf, "%d samples across the street and its bed, the ground at "
                      "most %.2f m above the road", n, highest);
        check(n > 500 && highest < 0.05f, "a neighbour's shoulder stays off a road", buf);
    }

    // --- ...nor digs out its bed ------------------------------------------------
    // The other way round: a lane LOWER than the street beside it -- in a
    // cutting, or running down off it at a village fork -- eased the ground from
    // its own height back to the hills right across the street's bed, and the
    // street's pavement stood half a metre over the grass with the asphalt's
    // rolled edge hanging beside it like a wall. Built either way round, the
    // street's carriageway and bed are what the street grades alone.
    {
        // The ground across the street and its bed along the middle stretch;
        // the lane (none, built first, built last) 11 m off, a metre lower.
        auto across = [&](int lanePos, std::vector<float>& out) {
            RoadSet rs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
            const float x0 = -600.0f;
            RoadSystem* street = nullptr;
            RoadSystem* lane   = nullptr;
            if (lanePos == 0) { lane = &rs.active(); street = &rs.at(rs.add("Street")); }
            else {
                street = &rs.active();
                if (lanePos == 1) lane = &rs.at(rs.add("Lane"));
            }
            setRoad(*street, "Street", straightRun(x0, -120.0f, 120.0f, 5), 6.5f);
            street->edgeWidth = 0.0f;
            street->shoulder  = 2.5f;
            street->bed       = 2.3f;
            if (lane) {
                setRoad(*lane, "Lane", straightRun(x0 + 11.0f, -120.0f, 120.0f, 5), 4.0f);
                lane->edgeWidth = 0.0f;
                lane->shoulder  = 2.5f;
                lane->bed       = 2.3f;
                for (int i = 0; i < 5; ++i) lane->setLift(i, -1.2f);
            }
            fitzel::TerrainEditField e;
            glm::vec2 a, b;
            rs.buildAll(e, a, b);
            // ...short of the bed's last metre: the ground there is a bilinear
            // blend with the first node of the shoulder.
            const float reach = street->surfaceHalf() + street->bed - e.cell;
            for (float z = -60.0f; z <= 60.0f; z += 3.0f)
                for (float off = 0.0f; off <= reach; off += 0.5f)
                    out.push_back(groundAfterCut(ts, e, {x0 + off, z}));
        };
        std::vector<float> alone, first, last;
        across(-1, alone);
        across(0, first);
        across(1, last);
        float worst = 0.0f;
        for (std::size_t i = 0; i < alone.size() && i < first.size() && i < last.size(); ++i)
            worst = std::max({worst, std::fabs(first[i] - alone[i]), std::fabs(last[i] - alone[i])});
        char buf[200];
        std::snprintf(buf, sizeof buf, "%zu samples over the street and its bed, the ground at most "
                      "%.3f m off what the street grades alone", alone.size(), worst);
        check(alone.size() > 300 && alone.size() == first.size() && alone.size() == last.size() &&
                  worst < 0.02f,
              "a lower neighbour leaves a road's bed alone", buf);
    }

    // --- The point list's bookkeeping (roadedit: the editor's Add/Delete point) ----
    // A bridge, a tunnel and a loop name their ends by control-point index: a point
    // inserted before an end shifts it up, one erased shifts it down, and a
    // structure ending ON the erased point goes with it. A new point takes the
    // height and cross-fall of its neighbours.
    {
        const int iP = roads.add("Points");
        RoadSystem& r = roads.at(iP);
        // z = -80, -48, -16, 16, 48, 80 at indices 0..5.
        setRoad(r, "Points", straightRun(200.0f, -80.0f, 80.0f, 6), 6.0f);
        r.setLift(3, 2.0f);
        r.setLift(4, 4.0f);
        r.setBank(3, 4.0f);
        r.setBank(4, 8.0f);
        r.bridges = {{1, 3}};
        r.tunnels = {{4, 5}};
        roadloop::Spec lp;
        lp.a = 2;
        lp.b = 4;
        r.loops = {lp};
        const int at = roadedit::insertPoint(r, 4, {200.0f, 32.0f});
        const bool shifted = at == 4 && r.roadPts.size() == 7 &&
                             r.bridges[0].a == 1 && r.bridges[0].b == 3 &&
                             r.tunnels[0].a == 5 && r.tunnels[0].b == 6 &&
                             r.loops[0].a == 2 && r.loops[0].b == 5;
        const bool inherits = std::fabs(r.liftOf(4) - 3.0f) < 1e-4f &&
                              std::fabs(r.bankOf(4) - 6.0f) < 1e-4f;
        const bool erased = roadedit::removePoint(r, 3) && r.roadPts.size() == 6 &&
                            r.bridges.empty() &&
                            r.tunnels.size() == 1 && r.tunnels[0].a == 4 && r.tunnels[0].b == 5 &&
                            r.loops.size() == 1 && r.loops[0].a == 2 && r.loops[0].b == 4;
        const bool outOfRange = !roadedit::removePoint(r, 99) && r.roadPts.size() == 6;
        // Where a click lands: between the points either side of it, or past an
        // open end -- extending the road there rather than splitting its last stretch.
        const bool picks = roadedit::insertIndex(r, {201.0f, -60.0f}) == 1 &&
                           roadedit::insertIndex(r, {200.0f, -120.0f}) == 0 &&
                           roadedit::insertIndex(r, {200.0f, 130.0f}) == 6;
        char buf[200];
        std::snprintf(buf, sizeof buf, "insert shifts %s, new point %s, erase %s, out of range %s, "
                      "click picks %s", shifted ? "ok" : "WRONG", inherits ? "inherits" : "WRONG",
                      erased ? "ok" : "WRONG", outOfRange ? "refused" : "WRONG",
                      picks ? "ok" : "WRONG");
        check(shifted && inherits && erased && outOfRange && picks,
              "adding and deleting points keeps bridges, tunnels and loops on theirs", buf);
    }

    // --- The road tool in the viewport (roadedit::handle), driven by the mouse -------
    // Through the frame's ViewportFrame, like every viewport tool: a handle is
    // grabbed where it is drawn and dragged across the ground, Ctrl raises it by
    // as many metres as the pointer moved at its depth, and a click on open
    // ground with the last point selected extends the road from there.
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename  = nullptr;
        io.DisplaySize  = ImVec2(1600.0f, 900.0f);
        io.DeltaTime    = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.ConfigInputTrickleEventQueue = false;

        const int iH = roads.add("Handles");
        roads.select(iH);
        RoadSystem& r = roads.active();
        setRoad(r, "Handles", straightRun(0.0f, -20.0f, 20.0f, 3), 6.0f);

        // Looking down at the road from 40 m up and 40 m back, over flat ground.
        const glm::vec3 eye(0.0f, 40.0f, 40.0f);
        ViewportFrame view;
        view.viewProj = glm::perspective(glm::radians(60.0f), 1600.0f / 900.0f, 0.1f, 2000.0f) *
                        glm::lookAt(eye, glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        view.w = 1600.0f;
        view.h = 900.0f;
        view.hovered     = true;
        view.cameraPos   = eye;
        view.cameraFront = glm::normalize(-eye);
        view.cameraFov   = 60.0f;
        view.groundAt    = [](float, float) { return 0.0f; };
        view.pickTerrain = [](glm::vec2 ndc, const glm::mat4& vp, glm::vec3& hit) {
            const glm::mat4 inv = glm::inverse(vp);
            glm::vec4 pn = inv * glm::vec4(ndc, -1.0f, 1.0f); pn /= pn.w;
            glm::vec4 pf = inv * glm::vec4(ndc,  1.0f, 1.0f); pf /= pf.w;
            const glm::vec3 o(pn), d = glm::normalize(glm::vec3(pf) - glm::vec3(pn));
            if (std::fabs(d.y) < 1e-6f) return false;
            const float s = -o.y / d.y;
            if (s < 0.0f) return false;
            hit = o + d * s;
            return true;
        };

        int  sel = -1, sel2 = -1;
        bool dragging = false, dragHeight = false;
        int  begins = 0;
        std::vector<std::string>                   ends;
        std::vector<std::pair<int, glm::vec2>>     adds;
        roadedit::Context rc{roads, sel, sel2, dragging, dragHeight};
        rc.view        = view;
        rc.beginEdit   = [&] { ++begins; };
        rc.endEdit     = [&](const char* label) { ends.push_back(label); };
        rc.editOpen    = [] { return false; };
        rc.addPoint    = [&](int at, glm::vec2 q) { adds.push_back({at, q}); };
        rc.deletePoint = [](int) {};

        auto toPx = [&](const glm::vec3& w) {
            ImVec2 s;
            view.toScreen(w, s);
            return glm::vec2(s.x, s.y);
        };
        auto ndcOf = [&](glm::vec2 px) {
            return glm::vec2(px.x / view.w * 2.0f - 1.0f, 1.0f - px.y / view.h * 2.0f);
        };
        auto handleAt = [&](int i) {   // where the tool draws point i's handle
            return glm::vec3(r.roadPts[i].x, 0.10f + r.liftOf(i), r.roadPts[i].y);
        };
        auto frame = [&](glm::vec2 px, bool lmb, bool ctrl) {
            rc.view.mousePos = ImVec2(px.x, px.y);
            rc.view.mouseNdc = ndcOf(px);
            io.AddMousePosEvent(px.x, px.y);
            io.AddKeyEvent(ImGuiMod_Ctrl, ctrl);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, lmb);
            ImGui::NewFrame();
            ImGui::Begin("Scene");
            roadedit::handle(rc);
            ImGui::End();
            ImGui::Render();
        };

        // Grab the middle handle and pull it 120 px to the right.
        const glm::vec2 h1 = toPx(handleAt(1));
        frame(h1, false, false);
        frame(h1, true, false);
        const bool grabbed = sel == 1 && dragging && !dragHeight && begins == 1;
        for (int i = 1; i <= 3; ++i) frame(h1 + glm::vec2(40.0f * i, 0.0f), true, false);
        glm::vec3 under;
        view.pickTerrain(ndcOf(h1 + glm::vec2(120.0f, 0.0f)), view.viewProj, under);
        frame(h1 + glm::vec2(120.0f, 0.0f), false, false);
        const bool moved = glm::length(r.roadPts[1] - glm::vec2(under.x, under.z)) < 1e-3f &&
                           r.roadPts[1].x > 1.0f && !dragging &&
                           ends.size() == 1 && ends[0] == std::string("Move point");
        char buf[200];
        std::snprintf(buf, sizeof buf, "grabbed %s, now at (%.2f, %.2f) under the pointer %s",
                      grabbed ? "yes" : "NO", r.roadPts[1].x, r.roadPts[1].y, moved ? "yes" : "NO");
        check(grabbed && moved, "a road handle is grabbed where it is drawn and dragged across the ground", buf);

        // Ctrl-grab it and raise it 50 px: 50 of the view's metres-per-pixel at the handle.
        const glm::vec2 h1b = toPx(handleAt(1));
        const float mpp = rc.view.metresPerPixel(handleAt(1));
        frame(h1b, false, true);
        frame(h1b, true, true);
        const bool heightGrab = dragging && dragHeight;
        frame(h1b + glm::vec2(0.0f, -50.0f), true, true);
        frame(h1b + glm::vec2(0.0f, -50.0f), false, true);
        const bool raised = std::fabs(r.liftOf(1) - 50.0f * mpp) < 1e-4f &&
                            ends.size() == 2 && ends[1] == std::string("Raise point");
        std::snprintf(buf, sizeof buf, "lift %.3f m for 50 px at %.4f m/px", r.liftOf(1), mpp);
        check(heightGrab && raised, "Ctrl raises it by as much as the pointer moved, at its depth", buf);

        // The last point selected, a click on open ground past it extends the road.
        sel = 2;
        const glm::vec2 past = toPx(glm::vec3(0.0f, 0.0f, 32.0f));
        frame(past, false, false);
        frame(past, true, false);
        frame(past, false, false);
        const bool extended = adds.size() == 1 && adds[0].first == 3 &&
                              glm::length(adds[0].second - glm::vec2(0.0f, 32.0f)) < 1e-2f;
        std::snprintf(buf, sizeof buf, "%d point(s) added%s", static_cast<int>(adds.size()),
                      adds.empty() ? "" : adds[0].first == 3 ? " after the last" : " somewhere else");
        check(extended, "a click past the selected end extends the road from there", buf);

        ImGui::DestroyContext();
    }

    // --- An Autobahn (RoadSystem::Kind::Motorway) ---------------------------------
    // A kilometre of it across the hills: on its grade line it climbs no more
    // than 4 %, each carriageway falls from the median outward, the barrier
    // stands in the median, the cuttings and banks keep to 1:1.5, it builds the
    // same twice, a lane crossing it on the level is no junction, a bridge
    // carrying a lane over it keeps its columns off the carriageway, and the
    // vegetation keeps off its whole width while the lanes keep theirs.
    {
        RoadSet rs(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
        RoadSystem& m = rs.active();
        constexpr float kZ = -900.0f;
        setRoad(m, "A 7", acrossRun(kZ, -500.0f, 500.0f, 26), 25.5f);
        m.applyKind(RoadSystem::Kind::Motorway);
        fitzel::TerrainEditField e;
        glm::vec2 a, b;
        rs.buildAll(e, a, b);
        char buf[240];

        // 1. The grade line, measured over 30 m as the world generator measures.
        const std::vector<glm::vec2>& cl = m.centerline();
        const std::vector<float>& cy = m.centerlineY();
        float steepest = 0.0f, deepest = 0.0f;
        std::size_t j = 0;
        for (std::size_t i = 0; i < cl.size(); ++i) {
            while (j < cl.size() && glm::length(cl[j] - cl[i]) < 30.0f) ++j;
            if (j >= cl.size()) break;
            steepest = std::max(steepest, std::fabs(cy[j] - cy[i]) / glm::length(cl[j] - cl[i]));
            deepest = std::max(deepest, std::fabs(cy[i] - terrainBaseHeight(ts, cl[i].x, cl[i].y)));
        }
        std::snprintf(buf, sizeof buf, "steepest %.2f %% over 30 m, %.1f m of cut or fill at most",
                      steepest * 100.0f, deepest);
        check(steepest <= 0.043f && deepest > 1.0f, "an Autobahn keeps to its grade line through the hills", buf);

        // 2. The median is the ridge: the outer edges stand lower by the fall.
        float ym = 0.0f, yl = 0.0f, yr = 0.0f;
        const bool got = m.surfaceHeightAt({0.0f, kZ}, m.surfaceHalf(), ym) &&
                         m.surfaceHeightAt({0.0f, kZ - 12.5f}, m.surfaceHalf(), yl) &&
                         m.surfaceHeightAt({0.0f, kZ + 12.5f}, m.surfaceHalf(), yr);
        const float want = 0.025f * (12.5f - 1.75f);
        std::snprintf(buf, sizeof buf, "median %.3f / %.3f m over the edges (want %.3f)", ym - yl, ym - yr, want);
        check(got && std::fabs((ym - yl) - want) < 0.01f && std::fabs((ym - yr) - want) < 0.01f,
              "each carriageway falls from the median outward", buf);

        // 3. The barrier: concrete standing 0.81 m over the median, nowhere else.
        int wall = 0, astray = 0;
        for (const glm::vec3& v : m.collVerts()) {
            float y = 0.0f;
            if (!m.surfaceHeightAt({v.x, kZ}, 1.0f, y)) continue;
            if (std::fabs(v.y - (y + 0.81f)) < 0.03f) {
                if (std::fabs(v.z - kZ) < 0.2f) ++wall; else ++astray;
            }
        }
        std::snprintf(buf, sizeof buf, "%d barrier-top vertices in the median, %d elsewhere", wall, astray);
        check(m.hasBridges() && m.hasLines() && wall > 100 && astray == 0,
              "a concrete barrier stands down the median", buf);

        // 4. The side slopes, out past the verge: no steeper than 1:1.5 (with the
        //    cell grid's own say in it).
        // Measured against the hill's own slope there: where the land is
        // steeper than 1:1.5 already, a cutting meeting it cannot be gentler.
        float worstOver = 0.0f, worstSlope = 0.0f;
        glm::vec2 worstAt(0.0f);
        for (float x = -400.0f; x <= 400.0f; x += 20.0f)
            for (float s : {-1.0f, 1.0f})
                for (float off = 15.0f; off < m.gradeReach(); off += 1.0f) {
                    // Over 3 m: a slope, not the roughness of the ground on it.
                    const float g0 = groundAfterCut(ts, e, {x, kZ + s * off});
                    const float g1 = groundAfterCut(ts, e, {x, kZ + s * (off + 3.0f)});
                    const float n0 = terrainBaseHeight(ts, x, kZ + s * off);
                    const float n1 = terrainBaseHeight(ts, x, kZ + s * (off + 3.0f));
                    if (std::fabs(g0 - n0) < 0.5f && std::fabs(g1 - n1) < 0.5f) continue;
                    const float allowed = std::max(1.0f / 1.5f, std::fabs(n1 - n0) / 3.0f);
                    const float over = std::fabs(g1 - g0) / 3.0f / allowed;
                    if (over > worstOver) { worstOver = over; worstSlope = std::fabs(g1 - g0) / 3.0f; worstAt = {x, kZ + s * off}; }
                }
        std::snprintf(buf, sizeof buf, "steepest earthwork 1:%.2f at %.0f,%.0f (%.2f of what the land allows), reach %.0f m",
                      worstSlope > 0.0f ? 1.0f / worstSlope : 99.0f, worstAt.x, worstAt.y, worstOver, m.gradeReach());
        check(worstOver <= 1.15f, "its cuttings and banks keep to 1:1.5", buf);
        if (std::getenv("RC_SLOPE"))
            for (float off = 0.0f; off < 30.0f; off += 0.5f) {
                const float sz = worstAt.y > kZ ? 1.0f : -1.0f;
                float ry = 0.0f;
                m.surfaceHeightAt({worstAt.x, kZ}, 1.0f, ry);
                std::printf("      %5.1f  graded %7.2f  land %7.2f  road %7.2f\n", off,
                            groundAfterCut(ts, e, {worstAt.x, kZ + sz * off}),
                            terrainBaseHeight(ts, worstAt.x, kZ + sz * off), ry);
            }

        // 5. Built twice, the same corridor.
        const auto first = e.deltas;
        rs.buildAll(e, a, b);
        float worst = 0.0f;
        bool same = first.size() == e.deltas.size();
        for (const auto& [k, d] : first) {
            const auto it = e.deltas.find(k);
            if (it == e.deltas.end()) { same = false; break; }
            worst = std::max(worst, std::fabs(it->second - d));
        }
        std::snprintf(buf, sizeof buf, "%zu cells, worst %.6f m", first.size(), worst);
        check(same && worst == 0.0f, "an Autobahn's second Build is identical", buf);

        // 6. A lane drawn across it on the level: no junction -- it vetoes them.
        const int iLane = rs.add("Feldweg");
        setRoad(rs.at(iLane), "Feldweg", straightRun(-200.0f, kZ - 100.0f, kZ + 100.0f, 5), 4.0f);
        rs.buildAll(e, a, b);
        std::snprintf(buf, sizeof buf, "%zu junction(s)", rs.junctions().size());
        check(rs.junctions().empty(), "an Autobahn meets no road on the level", buf);

        // 7. A lane carried over it on a bridge: up its ramps, a deck over the
        //    whole corridor, and no column on the carriageway.
        rs.remove(iLane);
        const int iOver = rs.add("Overpass");
        RoadSystem& o = rs.at(iOver);
        float ymo = 0.0f;
        m.surfaceHeightAt({100.0f, kZ}, 1.0f, ymo);
        const float zs[] = {kZ - 160.0f, kZ - 110.0f, kZ - 30.0f, kZ + 30.0f, kZ + 110.0f, kZ + 160.0f};
        o.clearPoints();
        for (float z : zs) {
            const float deck = ymo + 6.2f - terrainBaseHeight(ts, 100.0f, z);
            const bool onDeck = std::fabs(z - kZ) < 40.0f;
            o.insertPoint(static_cast<int>(o.roadPts.size()), {100.0f, z}, onDeck ? std::max(deck, 0.0f) : 0.0f);
        }
        o.applyKind(RoadSystem::Kind::Country);
        o.bridgeStyle.pierSpacing = 14.0f;
        o.bridges.push_back({2, 3});
        rs.buildAll(e, a, b);
        int onWay = 0;
        for (const glm::vec3& v : o.collVerts())
            if (std::fabs(v.z - kZ) < m.surfaceHalf() && v.y < ymo + 2.0f) ++onWay;
        float yo = 0.0f;
        const bool over = o.surfaceHeightAt({100.0f, kZ}, 3.5f, yo);
        std::snprintf(buf, sizeof buf, "deck %.1f m over the Autobahn, %d concrete vertices on its carriageway, "
                      "%zu junction(s)", yo - ymo, onWay, rs.junctions().size());
        check(over && yo - ymo > 5.0f && o.hasBridges() && onWay == 0 && rs.junctions().empty(),
              "a bridge over it keeps its piers off the carriageway", buf);

        // 9. One direction of a real place's Autobahn on its own: it falls to
        //    the hard shoulder on the driver's right. The section's positive
        //    side is the driver's left, so drive along +Z and the right is -X.
        {
            RoadSet one(lit, assetDb, streamer, FITZEL_TEXTURE_DIR);
            RoadSystem& c = one.active();
            setRoad(c, "Richtungsfahrbahn", straightRun(1300.0f, -150.0f, 150.0f, 5), 10.5f);
            c.applyKind(RoadSystem::Kind::Motorway);
            c.width  = 10.5f;
            c.median = 0.0f;
            c.oneway = true;
            fitzel::TerrainEditField e1;
            glm::vec2 a1, b1;
            one.buildAll(e1, a1, b1);
            const glm::vec2 fwd(0.0f, 1.0f), rightOfDriver(-fwd.y, fwd.x);   // up x forward is the left
            float yl = 0.0f, yr = 0.0f;
            const bool ok = c.surfaceHeightAt(glm::vec2(1300.0f, 0.0f) - rightOfDriver * 5.0f, 6.0f, yl) &&
                            c.surfaceHeightAt(glm::vec2(1300.0f, 0.0f) + rightOfDriver * 5.0f, 6.0f, yr);
            std::snprintf(buf, sizeof buf, "left edge %.3f m over the right (want %.3f); hard shoulder from %.2f m",
                          yl - yr, 0.025f * 10.5f * (10.0f / 10.5f), c.laneEnd());
            check(ok && std::fabs((yl - yr) - 0.25f) < 0.01f && c.laneEnd() < 0.0f,
                  "one direction alone falls to the hard shoulder on the right", buf);
        }

        // 8. The vegetation: the Autobahn's run is widened past the lanes' clearance.
        const std::vector<glm::vec2> lines = rs.centerlines();
        const float clear = rs.maxWidth() * 0.5f + 3.0f;
        const float dm = std::sqrt(roadDistanceSq(lines, 0.0f, kZ + m.surfaceHalf() + 1.0f));
        const float dl = std::sqrt(roadDistanceSq(lines, 100.0f + 6.0f, kZ - 140.0f));
        LineIndex idx(lines);
        const float dmi = std::sqrt(idx.distanceSq(0.0f, kZ + m.surfaceHalf() + 1.0f, clear));
        std::snprintf(buf, sizeof buf, "clearance %.1f m; at the Autobahn's verge %.1f (index %.1f), "
                      "6 m off the lane %.1f", clear, dm, dmi, dl);
        check(dm < clear && std::fabs(dm - dmi) < 1e-3f && dl > 6.0f - 1e-3f - 0.0f && dl < clear,
              "trees keep off an Autobahn's whole width and lanes keep their own", buf);
    }

    std::printf(g_fails ? "\nroadcheck: %d FAILED\n" : "\nroadcheck: all good\n",
                g_fails);
    return g_fails ? 1 : 0;
}
