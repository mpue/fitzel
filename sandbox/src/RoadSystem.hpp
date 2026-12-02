#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>

#include <fitzel/graphics/Material.hpp>
#include <fitzel/graphics/Mesh.hpp>
#include <fitzel/graphics/Texture.hpp>

#include "CityGen.hpp"
#include "RoadBridge.hpp"
#include "RoadDecal.hpp"
#include "RoadJunction.hpp"
#include "RoadLoop.hpp"
#include "RoadSide.hpp"
#include "RoadTunnel.hpp"

namespace fitzel {
class Shader;
class TerrainStreamer;
class AssetDatabase;
struct TerrainEditField;
}

// A road is a ribbon mesh lofted along a Catmull-Rom spline through control
// points. Editing is now two-phase: while the user drags control points only a
// *preview* of the smoothed spline is shown (see previewGeometry); nothing is
// committed. Pressing Build embeds the road into the terrain -- it grades a
// smoothed longitudinal profile into the terrain deformation field so the ground
// under the road is flush and gently sloped, then lofts the render mesh + physics
// collider on that graded profile, so the finished road is cleanly drivable. The
// control-point editor (viewport handles + panel) stays in main and drives
// roadPts directly.
//
// A gap the road should fly over rather than be banked across is marked by the
// user: `bridges` names pairs of control points to carry on a deck, and Build
// leaves the terrain between them alone (see RoadBridge.hpp).
class RoadSystem {
public:
    RoadSystem(fitzel::Shader& lit, fitzel::AssetDatabase& assetDb,
               fitzel::TerrainStreamer& streamer, const std::string& texDir);

    // Commit the road: grade a smoothed corridor into `edit` (the terrain
    // deformation field) relative to the *base* terrain -- so re-building the
    // same road is idempotent -- then loft the render mesh + collider on that
    // profile. Fills [outMin,outMax] with the world-space rectangle whose terrain
    // changed (already padded for the chunk rebuild) and returns true when the
    // terrain was modified. Clears everything and returns false for < 2 points.
    bool build(fitzel::TerrainEditField& edit, glm::vec2& outMin, glm::vec2& outMax) {
        return buildWith({}, edit, outMin, outMax);
    }

    // The same, told what junctions this road takes part in (see RoadJunction.hpp
    // and RoadSet::planJunctions, which is the only thing that knows them --
    // a crossing is a fact about two roads and no road can see the other).
    // With an empty plan this is build(), down to the byte.
    //
    // `claims`, when given, collects what this road wants of every cell its
    // corridor reaches, so that RoadSet can settle the cells two roads share once
    // all of them have said what they want -- see RoadSet::buildAll. (Each road
    // still writes its corridor into `edit` too; the settling overwrites it.)
    //
    // A carriageway or an apron that covers the cell OWNS it: the lowest of them
    // gets it, as within one road. Everything else -- bed, shoulder, a deck's
    // abutment -- is a weighted wish: full weight across the bed, falling off
    // steeply into the shoulder, and between two beds more for the nearer
    // carriageway. So a bed keeps a neighbour's shoulder off it, and the ground
    // between two roads at different heights is a slope from one to the other
    // rather than a step where the later one's corridor began.
    struct GradeClaim {
        float base  = 0.0f;   // the natural ground
        bool  owned = false;
        float ownY  = 0.0f;   // the lowest carriageway or apron over the cell
        int   n     = 0;      // how many weighted wishes, and the last of them
        float lastY = 0.0f;
        float wSum  = 0.0f, wY = 0.0f;
        float height() const {
            if (owned) return ownY;
            if (n == 1) return lastY;   // one road alone: exactly what it asked for
            return wSum > 0.0f ? wY / wSum : base;
        }
    };
    using GradeClaims = std::unordered_map<std::int64_t, GradeClaim>;
    bool buildWith(const roadjunction::Plan& jp, fitzel::TerrainEditField& edit,
                   glm::vec2& outMin, glm::vec2& outMax, GradeClaims* claims = nullptr);

    // Give back the ground this road's last Build graded: every cell its
    // corridor and its junction aprons wrote returns to the natural terrain, plus
    // whatever `keep(cellKey)` says another system still owns there (a river's
    // bed). For a road leaving the scene -- a town re-laying its streets -- so
    // the old street does not stay behind as a flat trench. Any road still in
    // the scene that shares those cells is re-cut by the Build that follows.
    // Returns false when no cell changed; [outMin,outMax] is the swept rect.
    bool releaseCorridor(fitzel::TerrainEditField& edit,
                         const std::function<float(std::int64_t)>& keep,
                         glm::vec2& outMin, glm::vec2& outMax) const;

    // How the road sees itself before any junction is applied: the centreline and
    // the profile layout() settled from the BASE terrain. Pass 1 of the two-pass
    // build. Deliberately unpulled -- see rule 1 in RoadJunction.hpp.
    roadjunction::Trace trace() const;

    // Rebuild only the render mesh + collider from the *current* terrain heights,
    // without touching the terrain. Used after a scene load, where the graded
    // corridor is already baked into the restored terrain edits.
    void rebuildMesh() { rebuildMeshWith({}); }
    void rebuildMeshWith(const roadjunction::Plan& jp);

    // Editor preview: the smoothed spline draped on the current terrain, as three
    // world-space polylines (centre + left/right edges). Empty for < 2 points.
    struct Preview {
        std::vector<glm::vec3> center, left, right;
        // Sample index of each control point in the polylines above (plus a
        // closing entry for the last point / the loop seam). Lets the editor
        // colour the stretch between two control points -- which is how a bridge
        // is named -- without knowing how the spline was sampled.
        std::vector<int> ptSample;
    };
    Preview previewGeometry() const;

    // Road surface height at world XZ, if within `halfWidth` of the centreline.
    // Over a bridged (elevated) stretch this is the deck top, not the terrain far
    // below -- so a hover craft can use it as ground and not sink through the
    // bridge. Cheap: projects onto the cached sampled centreline. Returns false
    // when off the road or the road isn't built.
    //
    // The answer follows the CROSS-FALL: on a banked stretch the carriageway at
    // the query point is `lateral * tan(bank)` off the centreline, and returning
    // the centreline height there would float a craft over the low edge and bury
    // it in the high one.
    // `maxY` is a ceiling that only REJECTS: surfaces above it are skipped, and
    // the NEAREST of what is left wins. That is what makes an underpass work --
    // where a road crosses itself, the flyover's deck is out of reach overhead
    // and the carriageway being driven answers instead.
    //
    // It must not select by height, and that is not a stylistic point. The hover
    // craft that asks this passes its OWN height as the ceiling, so an answer
    // chosen by height feeds back into the next question: a sample two metres
    // uphill slips in and out as the craft bobs, the ground moves by the
    // gradient, and the hover spring chases it. That version shipped once and
    // made gliders judder on every slope.
    //
    // `outDist2`, when asked for, comes back with the squared plan distance from
    // `xz` to the centreline of the stretch that answered. It exists so a caller
    // holding SEVERAL roads can choose between their answers by the same rule
    // this function uses within one -- see RoadSet::surfaceHeightAt. Choosing by
    // height there is the same mistake as choosing by height here, one level up:
    // it hands a craft driving under a flyover the deck overhead.
    bool surfaceHeightAt(const glm::vec2& xz, float halfWidth, float& outY,
                         float maxY = 1.0e9f, float* outDist2 = nullptr) const;

    // The raised edge resolved into the two numbers everything downstream wants:
    // how far out it reaches across the section, and how high it climbs. Derived
    // in one place so the mesh, the height query, the bridge decks and the graded
    // corridor cannot disagree about where the road stops.
    float edgeReach() const {
        return edgeWidth * std::cos(glm::radians(glm::clamp(edgeAngle, 0.0f, 90.0f)));
    }
    float edgeRise() const {
        return edgeWidth * std::sin(glm::radians(glm::clamp(edgeAngle, 0.0f, 90.0f)));
    }
    // Half the full drivable section: carriageway plus the lip beside it.
    float surfaceHalf() const { return width * 0.5f + edgeReach(); }
    // How far from the centreline the corridor grades the ground: the section,
    // the bed and the shoulder -- and with side slopes (`batter`) as far out as
    // the last build's earthworks reached.
    float gradeReach() const {
        return std::max(m_gradeReach, surfaceHalf() + bed + shoulder);
    }

    // Swap the surface texture (by file name; resolved against the scanned
    // texture dirs, see refreshTextures).
    void setSurface(const std::string& file);
    // Swap the emission (glow) map: the image whose lit texels make the road
    // glow -- centre lines, edge strips, Wipeout-style light channels. Pass "" for
    // none, which leaves the whole carriageway glowing flat in `emission` (or not
    // at all while `emissionStrength` is 0). The map is sampled across the road's
    // OWN width (see applyEmission), not with the asphalt's tiling, so a stripe
    // painted down the middle of the image stays down the middle of the road.
    void setEmission(const std::string& file);
    // Push the glow settings (colour, strength, map, UV scale) onto the surface
    // material. The UV scale depends on `width`/`texTile`/`emissionTile`, which
    // the editor changes freely, so the renderer calls this each frame rather
    // than trying to catch every edit.
    void applyEmission();

    // Swap the surface's normal map, which is what gives the asphalt its grain
    // under a low sun. Pass "" for none. The mesh needs no tangents: the lit shader
    // builds a frame from screen-space derivatives (see applyNormalMap).
    void setNormal(const std::string& file);

    // Swap the wetness map: a greyscale image saying where the water stands
    // (black dry, white fully wet). Any image will do -- it is read as a mask,
    // not as colour -- so it is picked from the same wide list as the glow map.
    // Pass "" for none, which puts the surface back to an even sheen.
    void setWetMap(const std::string& file);
    // The apron's own surface and its glow map (see junctionTex/junctionGlow).
    // "" for either puts that half back to the default described there.
    void setJunctionTex(const std::string& file);
    void setJunctionGlow(const std::string& file);
    // Take over another road's whole LOOK: surface, normal map, tiling, edge
    // fade, glow, wetness and puddles, and the junction sheets. Not its shape,
    // width or anything the corridor depends on. The caller re-lofts (tiling
    // and the junction sheet live in the mesh UVs) -- see RoadSet::rebuildMeshes.
    void copyLookFrom(const RoadSystem& other);
    // Push the wetness map + its tiling onto the surface and bridge materials.
    // Called every frame for the same reason applyEmission is: the tiling is
    // derived from width/texTile/wetTile, all of which the panel edits live.
    void applyWetness();

    // A stretch of road named by the two control points at its ends (indices into
    // roadPts, either order). Points move and vanish under the editor, so these are
    // validated on every build -- and main fixes them up when a point is deleted.
    //
    // Used for BOTH of the road's structures, because "which stretch" is the same
    // question for each: `bridges` carries the road over the ground, `tunnels`
    // takes it through. The two are mirror images down to this type.
    struct BridgeSpec {
        int a, b;
    };

    // Everything an editor edit can change about the road's *shape*: the state
    // an undo step has to put back. Small enough (a few hundred points) to
    // snapshot whole rather than describing deltas, the same trade ModifyEntityCmd
    // makes for entities. Surface/width/tunables are deliberately not in here --
    // they are not reachable through the point handles.
    struct Shape {
        std::vector<glm::vec2>      points;
        std::vector<float>          lifts;
        std::vector<float>          banks;
        std::vector<BridgeSpec>     bridges;
        std::vector<BridgeSpec>     tunnels;
        std::vector<roadloop::Spec> loops;
        bool                        closed = false;
        std::vector<roadside::Line>  sideObjects;
        std::vector<city::Biome>     biomes;
        std::vector<roaddecal::Decal> decalRules;
        // The label too: renaming a road is an edit like any other, and one that
        // is easy to do by accident in a list of them.
        std::string                  label;
    };
    Shape shape() const {
        return {roadPts, ptLift, ptBank, bridges, tunnels, loops, closed,
                sideLines, biomes, decals, name};
    }
    void  setShape(const Shape& s) {
        roadPts = s.points;
        ptLift  = s.lifts;
        ptLift.resize(roadPts.size(), 0.0f);
        ptBank  = s.banks;
        ptBank.resize(roadPts.size(), 0.0f);
        bridges = s.bridges;
        tunnels = s.tunnels;
        loops   = s.loops;
        closed  = s.closed;
        sideLines = s.sideObjects;
        biomes    = s.biomes;
        decals    = s.decalRules;
        name      = s.label;
        needsBuild = true;
        rebuildSideObjects(); // reflect a side-object undo/redo immediately
        rebuildCity();        // ...and a biome one
        rebuildDecals();      // ...and a decal one
    }

    // --- Control point edits -------------------------------------------------
    // The only operations that change how many control points there are: they
    // keep roadPts and ptLift in lockstep. Bridge indices are the caller's
    // business (main fixes those up, see removeRoadPoint/insertRoadPoint) --
    // these do not touch them.
    void  insertPoint(int at, glm::vec2 p, float lift = 0.0f, float bank = 0.0f);
    void  erasePoint(int at);
    void  clearPoints();
    // Height offset of point `i`, 0 if it has none (out of range, or a scene
    // saved before heights existed and only partly filled in).
    float liftOf(int i) const;
    void  setLift(int i, float lift);
    // Cross-fall of point `i` in degrees, 0 if it has none. Positive rolls the
    // road's RIGHT edge down (the way a track banks into a right-hand corner).
    float bankOf(int i) const;
    void  setBank(int i, float deg);

    // --- Scene persistence ---------------------------------------------------
    // The road's whole scene state: control points, build params, surface and
    // bridges. Not the meshes or the graded corridor -- those are re-derived on
    // load (the corridor rides along in the scene's terrain edits), exactly as
    // Build derives them, so there is one code path that decides what a road looks
    // like rather than two that can disagree.
    //
    // Runtime, not editor: the player loads scenes too.
    void save(nlohmann::json& j) const;
    void load(const nlohmann::json& j);

    // Rebuild the selectable surface + normal-map lists from the built-in content
    // texture dir plus the open project folder (`projectDir`, scanned recursively;
    // pass "" for none). Call it whenever the project changes so project-local road
    // textures appear in the pickers. Both selections are preserved by file name.
    void refreshTextures(const std::string& projectDir);

    // The normal map that goes with `file` by naming convention -- the same stem
    // with the colour token swapped for a normal one (asphalt_02_diff_4k.jpg ->
    // asphalt_02_nor_gl_4k.png). "" when the pack ships none. Used to follow the
    // surface picker, so choosing asphalt brings asphalt's grain with it instead of
    // making you find the matching file yourself.
    std::string normalFor(const std::string& file) const;

    // The junction sheet that goes with `file`, by the same naming convention:
    // the surface's own stem with "_crossing" on it (roads_basic.png ->
    // roads_basic_crossing.png), or, for a pack that spells its maps out, with
    // the colour token swapped for one (asphalt_02_diff_4k.jpg ->
    // asphalt_02_crossing_4k.png). "" when the pack ships none. Picking a
    // surface pulls this along, exactly as it pulls the normal map -- a pack
    // that went to the trouble of drawing a crossing should not have to be told
    // twice that it exists.
    std::string crossingFor(const std::string& file) const;

    // --- Accessors for the renderer / physics / vegetation -------------------
    const fitzel::Mesh& mesh() const { return m_mesh; }
    fitzel::Material&   material()   { return m_mat; }
    int                 verts() const { return m_verts; }
    bool                built() const { return m_verts > 0; }
    // The road's CONCRETE, as one mesh drawn separately from the asphalt ribbon:
    // bridge decks and piers, and tunnel bores and portals. Its collision is
    // already merged into collVerts/collIndices.
    //
    // The names still say "bridge" because that is what it carried first and
    // renaming them through the frame loop buys nothing: hasBridges() really asks
    // "is there any concrete", and it is true for a road with only a tunnel.
    const fitzel::Mesh& bridgeMesh()     const { return m_bridgeMesh; }
    fitzel::Material&   bridgeMaterial()       { return m_bridgeMat; }
    bool                hasBridges()     const { return m_bridgeVerts > 0; }
    // The loops, as carriageway. Drawn with the road's OWN surface material --
    // a loop is road, not structure -- but as its own mesh, because its geometry
    // cannot live in a ribbon that has one height per ground position.
    const fitzel::Mesh& loopMesh()       const { return m_loopMesh; }
    bool                hasLoops()       const { return m_loopVerts > 0; }
    // The junction aprons this road draws -- one flat plate per crossing it owns
    // (the lower-indexed road of the pair; a road crossing itself owns its own).
    // Its own material rather than the road's, because the carriageway's edge
    // fade is a function of the across-road U and the apron's U is world space:
    // sharing would dissolve the plate in stripes on any road with fadeWidth set.
    const fitzel::Mesh& junctionMesh()     const { return m_junctionMesh; }
    fitzel::Material&   junctionMaterial()       { return m_junctionMat; }
    bool                hasJunctions()     const { return m_junctionVerts > 0; }
    // The painted lines (see `lines`): one mesh in off-white paint, laid a hair
    // over the carriageway and following its crown and cross-fall.
    const fitzel::Mesh& lineMesh()         const { return m_lineMesh; }
    fitzel::Material&   lineMaterial()           { return m_lineMat; }
    bool                hasLines()         const { return m_lineVerts > 0; }
    // The setts along the edges (see `setts`), in their own stone material.
    const fitzel::Mesh& settsMesh()        const { return m_settsMesh; }
    fitzel::Material&   settsMaterial()          { return m_settsMat; }
    bool                hasSetts()         const { return m_settsVerts > 0; }
    // What the last build found here, for the panel and the viewport overlay.
    // OUTPUT ONLY -- never fed back into detection (RoadJunction.hpp, rule 2).
    const std::vector<roadjunction::Crossing>& junctions() const { return m_junctions; }
    // The built loops, for the sim: a craft rides these frames rather than the
    // flat centreline while it is on one (see RaceSim).
    const std::vector<roadloop::Loop>& loopGeometry() const { return m_loops; }

    // Side objects (guard rails, curbs, posts), derived from `sideLines` and the
    // current centreline -- regenerated by every mesh rebuild, not stored per
    // instance. Grouped by the model each line places, so the caller resolves the
    // model once and draws/collides the batch. main renders these (a model at each
    // transform) and gives each instance a static box collider in Play.
    struct SideBatch {
        std::string           model;      // asset ref to resolve (name/path/GUID)
        float                 scale = 1.0f;// carried from the line (uniform)
        bool                  knockable = false; // dynamic body in Play (flies off)
        float                 mass  = 8.0f;      // kg when knockable
        std::vector<roadside::Instance> instances;
    };
    const std::vector<SideBatch>& sideBatches() const { return m_sideBatches; }
    // Recompute only the side-object instances from the current centreline (cheap;
    // no terrain regrade, no ribbon reloft). A no-op until the road has been built
    // once -- side objects follow a committed centreline. Call after editing a line.
    void rebuildSideObjects();
    // Where one placement rule would put its objects on the CURRENT centreline,
    // without adding it to the road: the same walk rebuildSideObjects does (same
    // profile, same terrain drape), handed out so a tool can stamp something else
    // -- prefab instances, say -- exactly where a derived line would have sat.
    // Empty until the road has been built once.
    std::vector<roadside::Instance> placeLine(const roadside::Line& line) const;

    // --- Decals (see RoadDecal.hpp) ------------------------------------------
    // Images laid on the carriageway -- start grids, arrows, boost pads, stains.
    // Same bargain as the side objects one level down: `decals` are the saved
    // rules, the patches are derived from them and the current centreline and are
    // never written to the scene file, so a decal follows the road it was placed
    // on through every edit.
    //
    // One batch per rule (all of a rule's repeats share a mesh -- same image, same
    // material, one draw). The caller draws each with an IDENTITY model matrix;
    // the geometry is already in world space.
    struct DecalBatch {
        fitzel::Mesh                     mesh;
        fitzel::Material                 mat;
        std::shared_ptr<fitzel::Texture> tex;   // holds the binding alive
        // Straight out of the rule, so the renderer doesn't have to look it up:
        // a blended decal goes in the sorted transparent queue, a cut-out or
        // opaque one stays in the opaque queue where it costs nothing.
        bool  transparent = false;
        float opacity     = 1.0f;
    };
    const std::vector<DecalBatch>& decalBatches() const { return m_decalBatches; }
    // Re-derive the decal patches from the current centreline. Cheap (a few
    // hundred vertices a decal), so the panel calls it on every live edit; a
    // no-op until the road has been built once, like the side objects.
    void rebuildDecals();
    // Push the carriageway's per-frame surface state onto every decal material.
    // Called each frame for the same reason applyWetness is: neither uniform is
    // in the Renderer's baseline, so a material that doesn't write them inherits
    // the last draw's -- and a marking painted on a wet road should be wet.
    void applyDecalWetness(float wetness, float waterLevel);
    // Length of the built centreline in metres -- what a decal's `dist` is
    // measured along, so the editor can offer the road's actual extent instead of
    // an arbitrary slider range. 0 before the first build.
    float roadLength() const { return roaddecal::centerlineLength(m_centerline); }

    // --- Roadside city (see CityGen.hpp) -------------------------------------
    // Same deal as the side objects, one level up: `biomes` are the saved rules,
    // the district is derived from them and the current centreline and is never
    // written to the scene file. Regenerated by every mesh rebuild and by an
    // undo/redo, so the skyline follows the road the way the guard rails do.
    const city::District& district() const { return m_city; }
    // The uploaded meshes, parallel to district().batches -- the caller draws
    // batch i with cityMesh(i) and an IDENTITY model matrix (the geometry is
    // already in world space). The CPU copy in the batch is released after upload,
    // so this is the only place the district's vertices live.
    const fitzel::Mesh& cityMesh(std::size_t i) const { return m_cityMeshes[i]; }
    // Re-derive the district. Needs the shared building materials, which live in
    // the project's material library -- something a road has no business knowing
    // about, so the owner injects `cityPalettes` once at startup and this stays a
    // no-op until it does (the player wires it exactly as the editor does).
    void rebuildCity();
    std::function<std::vector<buildings::Palette>(const std::vector<city::Biome>&)>
        cityPalettes;
    // Would a pier standing at `foot` (world XZ, `r` metres across) under a
    // deck at `deckY` come down on ANOTHER road? Set by RoadSet, the only thing
    // that sees them all: a bridge carrying a lane over the Autobahn otherwise
    // drops its middle columns onto the carriageway. It lowers `floor` to the
    // other road's level where the foot stands on its earthworks -- a column on
    // the slope of a cutting reaches down into it, not to the ground that was
    // there before. Null = nothing to keep clear but this road's own underpasses.
    std::function<bool(glm::vec2 foot, float deckY, float r, float& floor)> pierBlocked;
    const std::vector<glm::vec3>&     collVerts()   const { return m_collVerts; }
    const std::vector<std::uint32_t>& collIndices() const { return m_collIndices; }
    const std::vector<glm::vec2>&     centerline()  const { return m_centerline; }
    // Every texture the road holds right now (null ones left out). RoadSet keeps
    // a new road's defaults alive while a scene's roads are made -- see load().
    std::vector<std::shared_ptr<fitzel::Texture>> heldTextures() const;
    // Road surface height per centreline sample -- the DECK top over a bridged
    // stretch, not the ground far below. Parallel to centerline() (same length
    // once the road is built), so anything already walking the centreline by arc
    // length gets the drivable height for free. Empty before the first build.
    const std::vector<float>&         centerlineY() const { return m_centerlineY; }
    // Cross-fall per centreline sample, in degrees, parallel to centerlineY().
    // Anything that stands OFF the centre of a banked road needs it: the
    // carriageway there is `lateral * tan(bank)` below the centreline, and a
    // craft that ignores it floats over the low edge and cuts into the high one.
    const std::vector<float>&         centerlineBank() const { return m_centerlineBank; }

    // --- Editor state the viewport handles + panel drive directly ------------
    // What this road is called in the road list (see RoadSet). A label and
    // nothing else: nothing is looked up by it, so two roads may share one.
    std::string              name = "Road";
    // The town (CitySystem, see CityPlan.hpp) that laid this road as one of its
    // streets, 0 for a road the author drew. The only link between the two:
    // re-planning a town's streets takes away exactly the roads carrying its id
    // and lays new ones, and leaves every other road alone. Saved as "town".
    int                      cityId = 0;
    std::vector<glm::vec2>   roadPts;          // control points (world x,z)
    // Per-point height offset in metres above the graded ground, one entry per
    // control point. 0 (the default, and what an older scene loads as) means
    // "follow the terrain", which is how the road behaved before heights
    // existed. Positive lifts the road onto an embankment, negative cuts it in;
    // either way the corridor grading pulls the ground along, so a raised
    // stretch is a dam rather than a floating ribbon -- use a bridge to span.
    //
    // Same length as roadPts, always. insert/erase/clearPoints below are the
    // only places that resize either, so the two cannot drift apart.
    std::vector<float>       ptLift;
    // Per-point cross-fall (banking) in degrees, one entry per control point,
    // same length as roadPts always. 0 (the default, and what an older scene
    // loads as) is a level carriageway, so nothing changes for existing tracks.
    // Positive rolls the RIGHT edge down, which is the way a track banks into a
    // right-hand corner. Ramped between points and lightly smoothed exactly like
    // ptLift, so a bank eases in rather than snapping on at one sample.
    //
    // This tilts the ribbon's CROSS-SECTION; it does not roll the road over. The
    // corridor grading follows the tilt (see build), so a banked stretch cuts its
    // own bed instead of having the terrain poke through its low edge.
    std::vector<float>       ptBank;
    bool                     closed    = false; // loop the spline back to the start
    bool                     enabled   = true;
    float                    width     = 5.0f;
    float                    texTile   = 8.0f; // world metres per texture tile
    float                    fadeWidth = 0.0f; // metres of edge alpha-fade (0 = off)
    // Raised edges: a lip that runs along both sides of the carriageway, so a
    // craft drifting wide is turned back down instead of sailing off the track.
    // Part of the road's own section rather than a side object, because a wall
    // you can drive up is surface, not scenery: it collides, the hover query
    // reads its height, and it banks with the road.
    //
    // `edgeWidth` is the band's width MEASURED ALONG THE SLOPE, so the angle can
    // go all the way to 90 (a vertical wall that high) without the geometry
    // blowing up on the way there. 0 = no lip, which is what every road saved
    // before this loads as.
    float                    edgeWidth = 0.0f;  // metres up the slope (0 = none)
    float                    edgeAngle = 35.0f; // degrees from the carriageway
    float                    rainRings = 1.0f; // drop-impact ring strength (0 = off)
    // The road's OWN wetness, independent of the weather: a permanently slick,
    // reflective carriageway under a clear sky, which is a look a track is
    // authored to have rather than something the rain happens to do to it. It
    // sets a FLOOR under the weather's value (the two take the higher of the
    // pair), so rain can still add to a dry-looking road and can never wash a
    // deliberately wet one back to matte. 0 (what every road saved before this
    // loads as) leaves the surface entirely at the weather's mercy, as before.
    //
    // One number, not two: in the shader wetness darkens the tarmac and sharpens
    // its highlight together (see lit.frag's rainWet), which is what makes it
    // read as wet rather than as varnished, and splitting the pair would mean
    // splitting that.
    float                    wetness   = 0.0f; // 0 = dry (weather only) .. 1 = soaked
    // Where that wetness actually stands. A road is never evenly wet -- water
    // pools where the camber lets it -- and an evenly mirrored carriageway reads
    // as plastic no matter how good the reflection is. `wetMap` names a greyscale
    // image (black dry, white wet), `wetTile` how many metres of road one tile of
    // it covers, and `wetVar` how much of it to believe. wetVar 0 (the default,
    // and what every road saved before this loads as) is the even sheen as before.
    std::string              wetMap;            // display name, "" = none
    float                    wetTile   = 26.0f; // metres per repeat, both ways
    float                    wetVar    = 0.0f;  // 0 = even .. 1 = fully map-driven
    // How wide the shore is: the band of map height over which a puddle goes from
    // dry to full depth. The map is read as a height field the rain fills up to a
    // level (see lit.frag), so this is what decides whether a puddle has an edge
    // you can see -- which is most of what tells the eye it is water and not a
    // stain -- or fades out like a soft grey smear.
    float                    wetShore  = 0.18f; // 0.02 = hard rim .. 0.6 = smear
    // Puddles on a carriageway are not round: water runs downhill and traffic
    // drags it, so a patch is longer than it is wide. This stretches the map
    // along the drive (1 = round, as the first version always was).
    float                    wetStretch = 2.5f; // 1 = round .. 4 = long streaks
    // How much a wet carriageway mirrors its surroundings through the scene
    // probe. Its own knob because it is the expensive half of the look: above 0
    // the frame pays for a cubemap capture whenever the road is wet (rain
    // included), so this is the switch to reach for when the frame rate matters
    // more than the puddles.
    float                    wetReflect = 0.45f; // 0 = sun sheen only .. 1 = mirror
    float                    grade     = 0.55f; // 0..1 longitudinal smoothing (flatter road)
    float                    shoulder  = 3.0f; // metres of terrain blend beyond the edge
    // Metres of LEVEL bed beyond the edge before the shoulder starts: the ground
    // graded to the road's own height, for what stands beside it -- a town
    // street's pavement, which would otherwise lie on the shoulder's blend back
    // to the natural ground and follow every bump in it.
    float                    bed       = 0.0f;
    // The carriageway's shape ACROSS, which no real road has flat. `crown` is
    // the fall from the middle to each edge in percent -- a rounded roof
    // profile, 2.5 on a German road, eased out to flat where an apron takes
    // over -- and 0 (what every road saved before it loads as) is the old flat
    // ribbon. `edgeDrop` is how far the asphalt's outer edge rolls down past
    // the ground beside it: the ribbon ends IN the ground instead of hanging
    // its few centimetres of clearance over it (0 = a bare edge; a road with
    // raised edges has none, the lip is its edge).
    float                    crown     = 0.0f;
    float                    edgeDrop  = 0.3f;
    // Painted lines (kLine* bits, 0 = none): the centre line, dashed `dash`
    // metres with twice that between (3 in a town, 6 out of it, as the German
    // rules have them; 0 = solid), and the edge lines a hand's width in from
    // the left and the right edge (as the road is drawn) -- one alone where the
    // other side has a kerb. Cut where an apron or a loop takes over.
    static constexpr int     kLineCentre = 1, kLineLeft = 2, kLineRight = 4,
                             kLineEdges = kLineLeft | kLineRight;
    int                      lines     = 0;
    float                    dash      = 3.0f;
    // Metres of granite setts along each edge, flush with the asphalt and down
    // over the rolled edge (0 = none): a village lane's edging. Two rows of
    // ten-centimetre stones is 0.24. Needs content/textures/setts_01_* (made by
    // tools/gen-ground-textures.py); without it the road simply has none.
    float                    setts     = 0.0f;
    // --- Lanes, and a carriageway per direction ----------------------------
    // A dual carriageway: `median` metres between the two directions' first
    // lanes, the central reservation (0 = one carriageway, which every road
    // saved before it loads as). The crown then falls ONE way on each
    // carriageway, straight from the median to the outer edge -- an
    // Autobahn's 2.5 % -- instead of the rounded roof; with `medianWall` a
    // concrete step barrier stands down the middle of it.
    //
    // `oneway` is the other half of the same idea: one carriageway of a road
    // whose other direction is drawn as a road of its own (a real place's
    // motorway, which the map draws as two, each the way it is driven). Its
    // crown falls across the whole width from the driver's left to the hard
    // shoulder on the right, and its lanes start on the left. (The section's
    // positive offsets are the driver's left: `side` is up x forward.)
    float                    median     = 0.0f;
    bool                     medianWall = true;
    bool                     oneway     = false;
    // Lanes per direction, for the paint (0 = the plain centre and edge lines
    // above). With lanes the centre bit lays the lane lines -- dashed `dash`
    // on, twice that off -- and, on a dual carriageway, the solid line along
    // each side of the median; the edge bits lay the broad solid line where
    // the outermost lane ends. What lies beyond it, out to `width`, is the
    // hard shoulder.
    int                      lanes      = 0;
    float                    laneWidth  = 3.75f;
    // The steepest the road may climb, in percent (0 = it follows the ground,
    // smoothed by `grade`, as every road saved before it). With a limit the
    // profile is a GRADE LINE: the highest line under the ground and the
    // lowest over it that keep to the limit, averaged and rounded off -- so it
    // cuts through a rise and is banked up across a dip, as much of one as of
    // the other, and the corridor grading makes the cuttings and embankments.
    float                    maxGrade   = 0.0f;
    // Side slopes of those earthworks, as run per rise (1.5 is the 1:1.5 of a
    // German embankment). The shoulder then widens wherever the road stands
    // above or below the ground, so a ten-metre fill falls away at that slope
    // instead of in a `shoulder`-wide wall. 0 = the fixed shoulder, as before.
    float                    batter     = 0.0f;

    // What kind of road this is. Picking one in the panel seeds the knobs
    // above -- width, section, paint, grading, the terms on which it meets
    // other roads -- the way every preset in this editor does; the road is
    // built from the knobs, never from the kind. Custom is anything set up by
    // hand. Saved as "kind" by index: append only.
    enum class Kind { Custom = 0, Country, Street, Lane, Motorway, Count };
    Kind                     kind       = Kind::Custom;
    static const char*       kindName(Kind k);
    // Set this road up as a `k` (see Kind). Leaves the drawing alone -- points,
    // bridges, side objects -- and the look (surface, glow, wetness).
    void                     applyKind(Kind k);
    // The fall across the section at `off` metres right of the centre, as the
    // crown's weight there (1 at the top, 0 at the low edge) and its slope
    // factor (the normal leans by crownRise * s). One definition for the
    // ribbon, the paint and the height query, so the three cannot disagree on
    // where a road with a median has its ridge.
    void                     crownAt(float off, float& w, float& s) const;
    // How high the top of that fall stands over the low edge at full crown.
    float                    crownTop() const;
    // Where the outermost lane ends, measured out from the centre: the hard
    // shoulder starts there (on a one-way carriageway it lies on the driver's
    // right, the negative side, and this is negative). 0 without lanes.
    float                    laneEnd() const;
    bool                     needsBuild = false; // roadPts/width/grade changed since Build
    bool                     vegDirty  = false; // road changed -> re-clear plants
    std::vector<std::string> texFiles;         // selectable diffuse textures (display names)
    int                      texSel = 0;
    std::vector<std::string> normFiles;        // selectable normal maps (display names)
    int                      normSel = -1;     // -1 = none (flat, lit by geometry alone)
    // Glow. `emissionStrength` 0 (the default, and what an older scene loads as)
    // means the road doesn't glow at all, so nothing changes for existing tracks.
    // With a map, only its lit texels glow; without one the whole surface does.
    // Emission is added after lighting, so a glowing road stays bright at night
    // and reads through fog -- the point of the whole feature.
    std::vector<std::string> emisFiles;        // selectable glow maps (display names)
    int                      emisSel = -1;     // -1 = none (glow the whole surface)
    glm::vec3                emission{1.0f};   // glow colour (multiplies the map)
    float                    emissionStrength = 0.0f; // 0 = off; >1 for a hard glow
    float                    emissionTile = 40.0f;    // metres per repeat ALONG the road

    std::vector<BridgeSpec> bridges;
    roadbridge::Params      bridgeStyle; // deck look, shared by all of them

    // Tunnels: the same idea pointed the other way (see RoadTunnel.hpp). A stretch
    // named here holds its line straight through a hill instead of milling a
    // cutting into it.
    std::vector<BridgeSpec> tunnels;
    roadtunnel::Params      tunnelStyle; // bore look, shared by all of them

    // Junctions (see RoadJunction.hpp). Nothing to author -- these are the terms
    // on which this road is willing to MEET another one, and the crossings
    // themselves are detected from the drawing on every build.
    roadjunction::Params    junctionStyle;
    // What the apron is surfaced with. Empty (the default) is the carriageway's
    // own asphalt, tiled in world space so the joint does not show -- which is
    // right for a junction that is just a place two roads overlap, and wrong for
    // one that is meant to LOOK like a junction. Name an image here and it is
    // mapped once across the plate, squared up with the crossing, so a painted
    // box junction or a give-way triangle lands where it was painted.
    //
    // A display name, resolved against the scanned texture lists like every other
    // one on the road (see refreshTextures): the lists are rebuilt per run, so an
    // index would not survive a project change. Picking a surface fills this in
    // from crossingFor() when the pack has a matching sheet.
    std::string             junctionTex;
    // The same for its markings under a night sky: an emission map fitted the
    // same way. Empty means the apron does not glow AT ALL -- deliberately not
    // "glow like the road", because a road glows through a map painted across
    // its own width, and a junction has no width to run it across. An evenly
    // lit slab where four glowing lanes meet reads as a hole in the lighting.
    std::string             junctionGlow;

    // Vertical loops (see RoadLoop.hpp). Saved as rules naming two control
    // points; the geometry is derived on every build, like a bridge deck.
    std::vector<roadloop::Spec> loops;

    // Side-object placement rules (see RoadSide.hpp). Saved with the road; the
    // instances they produce are derived, not saved.
    std::vector<roadside::Line> sideLines;

    // Decal rules (see RoadDecal.hpp). Saved with the road; the patches they
    // produce are derived, not saved.
    std::vector<roaddecal::Decal> decals;

    // Roadside city rules (see CityGen.hpp). Saved with the road; the buildings
    // they produce are derived, not saved.
    std::vector<city::Biome> biomes;
    bool  cityEnabled = true;
    // Hard ceiling on how many buildings a district may contain. A budget rather
    // than a warning: a frontage typo of 0.5 m would otherwise try to fill a
    // kilometre of road with two thousand towers before anyone could stop it.
    int   cityBudget  = 400;
    // Metres beyond which a building is not even submitted. The renderer culls by
    // frustum already; this is the cheap distance pass in front of it, and the one
    // knob that trades skyline depth for frame time.
    float cityRange   = 1200.0f;
    // ...and the second half of that trade, which is the one that actually pays:
    // below this many pixels of projected height, a chunk is not submitted at all.
    // Distance alone is a bad cull for a skyline, because the two things it cannot
    // tell apart are what a long view distance is FOR (a tower, still a hundred
    // pixels tall at a kilometre) and what is pure cost at that range (a row of
    // two-storey blocks, four pixels tall and standing behind the tower anyway).
    // A draw is a draw either way -- this renderer is bound by how many it issues,
    // not by their triangles -- so paying by what a chunk is worth on screen buys
    // most of the range back for free. 0 switches it off.
    float cityMinPixels = 7.0f;

private:
    // The sampled centreline plus everything derived from the *base* (procedural)
    // terrain under it. Measuring against the base rather than the current ground
    // is what makes a rebuild idempotent: the corridor a previous Build graded in
    // is ignored, so the road resolves to the same profile -- and the same bridge
    // spans -- however many times it is built.
    struct Layout {
        std::vector<glm::vec2>        center;
        std::vector<float>            prof;   // smoothed road surface height
        std::vector<float>            ground; // bare terrain under each sample
        std::vector<float>            gradeW; // 1 = grade ground to road, 0 = bridged
        std::vector<float>            bank;   // cross-fall per sample (degrees)
        std::vector<roadbridge::Span> spans;  // sample runs carried by a deck
        std::vector<roadtunnel::Span> bores;  // sample runs running through a hill
        std::vector<roadloop::Loop>   loops;  // vertical loops on this road
        // 1 = leave the ribbon's forward quad out at this sample, because a
        // junction apron covers it. Empty when there are none, exactly like the
        // loop footprints it sits beside.
        std::vector<char>             jcut;
    };
    // `jp` null (the default) is the road on its own: no pull, no cut, and a
    // Layout identical to the one every build before junctions existed produced.
    Layout layout(const roadjunction::Plan* jp = nullptr) const;

    // Per-sample height offset from ptLift: ramped between the control points
    // (whose sample indices are `ptSample`, as sampleCenterlineXZ hands them
    // back) and lightly smoothed. Empty when no point has a height set, which
    // is the caller's cue to skip the addition entirely. Shared by layout() and
    // previewGeometry() so the preview shows what Build will produce.
    // Ramp one per-control-point value (heights, cross-fall) out to every sample:
    // linear between the points, then lightly smoothed to round off the kink each
    // point leaves. Returns empty when every value is 0, which is the caller's cue
    // to skip the work entirely. Shared by ptLift and ptBank so the two cannot
    // drift into interpolating differently.
    std::vector<float> pointRamp(const std::vector<float>& perPoint,
                                 const std::vector<int>& ptSample,
                                 std::size_t samples) const;

    // Densely sample the Catmull-Rom centreline through roadPts (world XZ).
    // Sample density follows span length, so control point i is *not* at a fixed
    // sample stride: pass `ptSample` to get the sample index of each point (one
    // entry per control point, plus the closing one).
    std::vector<glm::vec2> sampleCenterlineXZ(
        std::vector<int>* ptSample = nullptr) const;
    // Loft the ribbon mesh + collider + veg centreline from the sampled centre and
    // its per-sample surface heights (already lifted onto the graded profile).
    // `loops` is passed in only to leave their stretches OUT of the ribbon: a loop
    // carries the road over that ground itself, and a flat carriageway drawn under
    // it as well is a second road nobody asked for (see roadloop::Loop::sa).
    void loft(const std::vector<glm::vec2>& center, const std::vector<float>& height,
              const std::vector<float>& bank,
              const std::vector<roadloop::Loop>& loops,
              const std::vector<char>& jcut,
              const roadjunction::Plan* jp = nullptr);
    // Build the road's concrete -- bridge decks and piers, tunnel bores and
    // portals -- into ONE mesh, and merge it into the collider. They share a mesh
    // and a material because they are the same cast concrete, and because a deck
    // and a bore are never both wanted at the same station anyway.
    // Must run after loft(), which owns (and clears) the collider arrays.
    void buildConcrete(const Layout& layout);
    // Loft the loop carriageways and merge them into the collider. Runs after
    // loft() and buildConcrete(), which own (and clear) the collider arrays.
    void buildLoops(const Layout& layout);
    // Lay the junction aprons this road owns and merge them into the collider.
    // Runs after loft() and the two above, which own (and clear) the collider
    // arrays. Also records the crossings for junctions().
    void buildJunctions(const roadjunction::Plan& jp);
    // Drop every mesh, collider and centreline (a road of fewer than 2 points).
    void clearGeometry();

    fitzel::AssetDatabase&   m_assetDb;
    fitzel::TerrainStreamer& m_streamer;
    std::string              m_texDir;
    std::vector<std::string> m_texPaths;  // full paths, parallel to texFiles
    std::vector<std::string> m_normPaths; // full paths, parallel to normFiles
    std::vector<std::string> m_emisPaths; // full paths, parallel to emisFiles

    // A display name from any of the scanned lists -> its full path on disk,
    // falling back to the content dir for a name that is no longer there.
    std::string resolveTexPath(const std::string& name) const;

    // Re-bind the apron's material to the carriageway's current surface. Called
    // wherever that surface changes, because the apron is drawn separately and
    // would otherwise keep the texture the road had when it was last built.
    void syncJunctionSurface();

    std::shared_ptr<fitzel::Texture> m_tex;     // kept alive while the material binds it
    std::shared_ptr<fitzel::Texture> m_normTex;
    std::shared_ptr<fitzel::Texture> m_emisTex;
    std::shared_ptr<fitzel::Texture> m_wetTex;
    std::shared_ptr<fitzel::Texture> m_junctionTex;
    std::shared_ptr<fitzel::Texture> m_junctionGlowTex;
    fitzel::Material         m_mat;
    fitzel::Mesh             m_mesh;
    int                      m_verts = 0;
    std::shared_ptr<fitzel::Texture> m_bridgeTex;
    fitzel::Material         m_bridgeMat;
    fitzel::Mesh             m_bridgeMesh;
    int                      m_bridgeVerts = 0;
    fitzel::Mesh             m_loopMesh;
    int                      m_loopVerts = 0;
    fitzel::Material         m_junctionMat;
    fitzel::Mesh             m_junctionMesh;
    int                      m_junctionVerts = 0;
    fitzel::Material         m_lineMat;
    fitzel::Mesh             m_lineMesh;
    int                      m_lineVerts = 0;
    std::shared_ptr<fitzel::Texture> m_settsTex;
    std::shared_ptr<fitzel::Texture> m_settsNormTex;
    fitzel::Material         m_settsMat;
    fitzel::Mesh             m_settsMesh;
    int                      m_settsVerts = 0;
    std::vector<roadjunction::Crossing> m_junctions;
    std::vector<roadloop::Loop> m_loops;
    std::vector<glm::vec3>       m_collVerts;   // road + bridge geometry for physics
    std::vector<std::uint32_t>   m_collIndices;
    std::vector<glm::vec2>       m_centerline;  // sampled centre (for veg masking)
    glm::vec4                    m_centerlineBox{1e30f, 1e30f, -1e30f, -1e30f}; // its min xz, max xz
    std::vector<float>           m_centerlineY; // road surface height per sample (deck over bridges)
    std::vector<float>           m_centerlineBank; // cross-fall per sample (degrees)
    std::vector<float>           m_centerlineCrown; // crown's rise at the middle per sample (m)
    // The median's concrete barrier, made by loft() on the ribbon's own
    // stations and appended to the concrete mesh by buildConcrete().
    fitzel::MeshData             m_wallMd;
    // How far out the last build graded, for releaseCorridor: with side slopes
    // that is more than half + bed + shoulder.
    float                        m_gradeReach = 0.0f;
    std::vector<SideBatch>       m_sideBatches; // derived side-object instances
    std::vector<DecalBatch>      m_decalBatches;// derived decal patches
    // Decal images by display name, held across a re-derive. The asset
    // database's own cache is weak, so without this every rebuildDecals() --
    // and the panel calls it on every frame of a slider drag -- would drop the
    // last owner of the texture and decode the file again from disk.
    std::unordered_map<std::string, std::shared_ptr<fitzel::Texture>> m_decalTex;
    city::District               m_city;        // derived roadside buildings
    std::vector<fitzel::Mesh>    m_cityMeshes;  // one per m_city.batches entry
};
