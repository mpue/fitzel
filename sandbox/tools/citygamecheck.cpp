// citygamecheck -- the city game's simulation (CityGame.hpp) on a made-up
// valley: a real town of a few streets taken over, plots zoned along its roads
// (off the roads, the river, the rails and each other, the same plots wherever
// the brush is), sites started by demand and finished, the money and the
// calendar, pulling down, streets, save and load, and three years run without
// anything running away. Pure simulation, no GL.
//
//   build/linux/bin/citygamecheck
//   build/linux/bin/citygamecheck --scene <file.fitzel>   (a real scene's towns
//       taken over -- derived on flat ground -- and a year run: the numbers the
//       game would start with)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <set>
#include <string>

#include <nlohmann/json.hpp>

#include "../src/CityGame.hpp"
#include "../src/CityPlan.hpp"
#include "../src/SceneTypes.hpp"

using namespace citygame;

namespace {

int g_fail = 0;
void check(bool ok, const std::string& what) {
    std::printf("  [%s] %s\n", ok ? " ok " : "FAIL", what.c_str());
    if (!ok) ++g_fail;
}

// The valley: ground rising gently to the north, steep past z = 400; a river
// along x = 300; a railway along z = -150. Streets: a main road along z = 0,
// side streets every 120 m north of it.
struct Valley {
    World w;
    cityplan::Rule town;
    std::vector<cityplan::Placed> placed;
};

Valley makeValley() {
    Valley v;
    v.w.groundAt = [](float x, float z) {
        float g = 0.01f * z + 0.002f * x;
        if (z > 400.0f) g += (z - 400.0f) * 0.6f;   // a hillside
        return g;
    };
    v.w.isWater = [](float x, float) { return std::fabs(x - 300.0f) < 12.0f; };
    auto road = [&](std::vector<glm::vec2> pts, float half, const std::string& name) {
        cityplan::RoadLine L;
        L.pts  = std::move(pts);
        L.half = half;
        L.name = name;
        v.w.roads.push_back(std::move(L));
    };
    road({{-400.0f, 0.0f}, {-100.0f, 0.0f}, {100.0f, 0.0f}, {280.0f, 0.0f}}, 3.5f, "Hauptstrasse");
    for (int k = 0; k < 3; ++k)
        road({{-300.0f + 120.0f * k, 0.0f}, {-300.0f + 120.0f * k, 300.0f}}, 3.0f,
             "Seitenweg " + std::to_string(k + 1));
    road({{-500.0f, -40.0f}, {500.0f, -40.0f}}, 9.0f, "Bundesstrasse");   // too wide to front
    road({{-250.0f, -100.0f}, {250.0f, -100.0f}}, 3.0f, "Bahnweg");       // the railway 50 m south
    v.w.rails.push_back({{-600.0f, -150.0f}, {600.0f, -150.0f}});
    v.w.roadsRevision = 1;

    // The map's town: houses along the first side street, a block on the main road.
    cityplan::Rule& r = v.town;
    r.name = "Talheim";
    r.grid.pattern = 2;
    auto data = std::make_shared<cityplan::RealData>();
    for (int k = 0; k < 8; ++k) {
        cityplan::Lot l;
        l.pos   = {-300.0f + 14.0f, 30.0f + 25.0f * k};
        l.front = {-1.0f, 0.0f};
        l.width = 10.0f;
        l.depth = 9.0f;
        l.zone  = cityplan::Zone::Houses;
        l.kind  = cityplan::realHouseKind(0, 2, 10.0f, 9.0f);
        l.hash  = 100U + static_cast<unsigned>(k);
        data->lots.push_back(l);
    }
    cityplan::Lot blk;
    blk.pos = {-200.0f, 14.0f};
    blk.front = {0.0f, -1.0f};
    blk.width = 24.0f; blk.depth = 12.0f;
    blk.zone = cityplan::Zone::Blocks;
    blk.floors = 5;
    data->lots.push_back(blk);
    cityplan::Lot school;
    school.pos = {-120.0f, 40.0f};
    school.front = {0.0f, -1.0f};
    school.width = 46.0f; school.depth = 40.0f;
    school.civic = static_cast<int>(civic::Kind::School);
    data->lots.push_back(school);
    cityplan::Lot hall;   // a works on the main road
    hall.pos = {150.0f, 30.0f};
    hall.front = {0.0f, -1.0f};
    hall.width = 40.0f; hall.depth = 36.0f;
    hall.civic = static_cast<int>(civic::Kind::Industry);
    data->lots.push_back(hall);
    data->rehash();
    r.real = data;
    // Built as the town generator would report it (one lot it "did not build").
    for (std::size_t k = 0; k + 1 < data->lots.size(); ++k) {
        cityplan::Placed p;
        p.pos    = data->lots[k].pos;
        p.street = k < 8 ? "Seitenweg 1" : "Hauptstrasse";
        p.number = static_cast<int>(k) + 1;
        v.placed.push_back(p);
    }
    cityplan::Placed last;
    last.pos = data->lots.back().pos;
    v.placed.push_back(last);
    return v;
}

bool boxesOverlap(const Plot& a, const Plot& b) {
    auto corners = [](const Plot& p, glm::vec2 out[4]) {
        const glm::vec2 v(-p.u.y, p.u.x);
        out[0] = p.c - p.u * p.hu - v * p.hv;
        out[1] = p.c + p.u * p.hu - v * p.hv;
        out[2] = p.c + p.u * p.hu + v * p.hv;
        out[3] = p.c - p.u * p.hu + v * p.hv;
    };
    glm::vec2 ca[4], cb[4];
    corners(a, ca);
    corners(b, cb);
    const glm::vec2 axes[4] = {a.u, {-a.u.y, a.u.x}, b.u, {-b.u.y, b.u.x}};
    for (const glm::vec2& ax : axes) {
        float a0 = 1e30f, a1 = -1e30f, b0 = 1e30f, b1 = -1e30f;
        for (int k = 0; k < 4; ++k) {
            a0 = std::min(a0, glm::dot(ca[k], ax)); a1 = std::max(a1, glm::dot(ca[k], ax));
            b0 = std::min(b0, glm::dot(cb[k], ax)); b1 = std::max(b1, glm::dot(cb[k], ax));
        }
        if (a1 < b0 + 0.01f || b1 < a0 + 0.01f) return false;
    }
    return true;
}

float segDist(glm::vec2 p, glm::vec2 a, glm::vec2 b) {
    const glm::vec2 ab = b - a;
    const float t = glm::clamp(glm::dot(p - a, ab) / std::max(glm::dot(ab, ab), 1e-9f), 0.0f, 1.0f);
    return glm::length(p - (a + ab * t));
}

void valleyChecks() {
    Tuning t;
    Valley v = makeValley();

    std::printf("Take-over\n");
    City c;
    takeOver(c, {v.town}, {v.placed}, t);
    check(c.name == "Talheim", "named after its town");
    check(c.plots.size() == 11, "one plot per lot the town built (" + std::to_string(c.plots.size()) + ")");
    int low = 0, high = 0, svc = 0;
    bool caps = true;
    for (const Plot& p : c.plots) {
        low += p.zone == Zone::Low;
        high += p.zone == Zone::High;
        svc += p.zone == Zone::Service;
        caps &= p.capacity > 0 && p.real >= 0 && p.state == State::Built;
    }
    check(low == 8 && high == 1 && svc == 1, "houses, the block and the school zoned as what they are");
    check(caps, "every one of them built, with room for people or jobs");
    check(c.plots.front().address == "Seitenweg 1 1", "addresses from the town (" + c.plots.front().address + ")");
    check(c.stats.residents > 30 && c.stats.residents < 400,
          "a plausible number of people (" + std::to_string(c.stats.residents) + ")");
    check(c.money == t.startMoney, "the starting money");

    std::printf("Calendar\n");
    check(dateText(0, 2027) == "1. Januar 2027", dateText(0, 2027));
    check(dateText(59, 2027) == "1. M\xc3\xa4rz 2027", dateText(59, 2027));
    check(dateText(365 + 59, 2027) == "29. Februar 2028", "leap year: " + dateText(365 + 59, 2027));

    std::printf("Zoning\n");
    Index ix;
    ix.sync(c, v.w);
    const std::vector<Candidate> ca = candidates(c, v.w, ix, {-180.0f, 150.0f}, 60.0f, Zone::Low);
    check(!ca.empty(), "plots offered along the side street (" + std::to_string(ca.size()) + ")");
    bool offRoad = true, dry = true, apart = true, offMap = true;
    for (std::size_t i = 0; i < ca.size(); ++i) {
        Plot a;
        a.c = ca[i].c; a.u = ca[i].u; a.hu = ca[i].hu; a.hv = ca[i].hv;
        for (const cityplan::RoadLine& L : v.w.roads)
            for (std::size_t k = 1; k < L.pts.size(); ++k)
                if (segDist(a.c, L.pts[k - 1], L.pts[k]) < L.half + 1.0f) offRoad = false;
        dry &= !v.w.isWater(a.c.x, a.c.y);
        for (std::size_t j = i + 1; j < ca.size(); ++j) {
            Plot b;
            b.c = ca[j].c; b.u = ca[j].u; b.hu = ca[j].hu; b.hv = ca[j].hv;
            if (boxesOverlap(a, b)) apart = false;
        }
        for (const Plot& p : c.plots) {
            Plot fp = p;
            fp.c = p.lot.pos; fp.u = {-p.lot.front.y, p.lot.front.x};
            fp.hu = 0.5f * p.lot.width; fp.hv = 0.5f * p.lot.depth;
            if (boxesOverlap(a, fp)) offMap = false;
        }
    }
    check(offRoad, "none of them on a road");
    check(dry, "none in the river");
    check(apart, "none overlapping another");
    check(offMap, "none on the map's houses");
    // Along the Bundesstrasse (too wide) and the hillside: nothing.
    const auto wide = candidates(c, v.w, ix, {450.0f, -60.0f}, 30.0f, Zone::Low);
    check(wide.empty(), "nothing along a through road that wide");
    const auto steep = candidates(c, v.w, ix, {-180.0f, 420.0f}, 15.0f, Zone::Low);
    check(steep.empty(), "nothing up the hillside");
    // The same stretch from two brush positions: the same plots.
    const auto a1 = candidates(c, v.w, ix, {-180.0f, 120.0f}, 50.0f, Zone::Low);
    const auto a2 = candidates(c, v.w, ix, {-180.0f, 140.0f}, 50.0f, Zone::Low);
    int same = 0;
    for (const Candidate& x : a1)
        for (const Candidate& y : a2)
            if (glm::length(x.c - y.c) < 0.01f) ++same;
    check(same >= 3, "a stable plot pattern wherever the brush is (" + std::to_string(same) + " shared)");
    // Industry next to the railway: kept off the track.
    const auto byRail = candidates(c, v.w, ix, {0.0f, -100.0f}, 80.0f, Zone::Industrial);
    bool railOk = !byRail.empty();
    for (const Candidate& k : byRail) railOk &= std::fabs(k.c.y + 150.0f) > k.hv + 5.0f;
    check(railOk, "industry beside the railway, kept off it (" + std::to_string(byRail.size()) + " offered)");

    const int zoned = zone(c, v.w, ca, Zone::Low, t);
    check(zoned == static_cast<int>(ca.size()), "zoned what was offered");
    ix.sync(c, v.w);
    const auto again = candidates(c, v.w, ix, {-180.0f, 150.0f}, 60.0f, Zone::Low);
    check(again.empty(), "a zoned stretch offers nothing more (" + std::to_string(again.size()) + ")");
    bool addr = true;
    for (const Plot& p : c.plots) if (p.real < 0) addr &= !p.address.empty();
    check(addr, "zoned plots have an address (" + c.plots.back().address + ")");
    const int pa = plotAt(c, ix, ca.front().c);
    check(pa > 0 && c.plot(pa)->state == State::Zoned, "a zoned plot is found by its ground");

    // Commercial and industry too.
    zone(c, v.w, candidates(c, v.w, ix, {-60.0f, 40.0f}, 70.0f, Zone::Commercial), Zone::Commercial, t);
    ix.sync(c, v.w);
    zone(c, v.w, candidates(c, v.w, ix, {120.0f, -20.0f}, 120.0f, Zone::Industrial), Zone::Industrial, t);
    ix.sync(c, v.w);

    std::printf("Growth\n");
    c.roadMetres = 1800.0;
    const int people0 = c.stats.residents;
    const double money0 = c.money;
    int sitesSeen = 0, builtNew = 0;
    for (int d = 0; d < 120; ++d) {
        stepDay(c, v.w, t);
        sitesSeen = std::max(sitesSeen, c.stats.sites);
    }
    for (const Plot& p : c.plots) builtNew += p.real < 0 && p.state == State::Built;
    check(sitesSeen > 0, "demand starts building sites (" + std::to_string(sitesSeen) + " at once)");
    check(builtNew > 0, "and they get finished (" + std::to_string(builtNew) + " new buildings)");
    check(c.stats.residents > people0, "people move in (" + std::to_string(people0) + " -> " +
                                           std::to_string(c.stats.residents) + ")");
    check(c.money != money0, "the books are kept");
    bool monthNews = false;
    for (const News& n : c.news) monthNews |= n.text.rfind("Haushalt Januar", 0) == 0;
    check(monthNews, "a month's balance in the news");
    check(c.lastMonth.income() > 0.0 && c.lastMonth.roads > 0.0, "income and road upkeep booked");
    check(!c.changed.empty(), "the scene is told what changed");

    std::printf("Pulling down\n");
    const int houseId = c.plots.front().id;
    const double before = c.money;
    check(demolish(c, houseId, t), "a map house pulled down");
    check(c.plot(houseId)->state == State::Gone, "it is gone");
    check(std::fabs(before - c.money - t.demolishHouse) < 0.01, "and it was paid for");
    int ours = -1;
    for (const Plot& p : c.plots) if (p.real < 0 && p.state == State::Built) { ours = p.id; break; }
    if (ours > 0) {
        check(demolish(c, ours, t), "one of ours pulled down");
        check(c.plot(ours)->state == State::Zoned, "its plot stays zoned");
    }
    ix.sync(c, v.w);
    const glm::vec2 freed = c.plot(houseId)->lot.pos;
    check(plotAt(c, ix, freed) < 0, "nothing stands where the house was");
    City broke = c;
    broke.money = 10.0;
    int someBuilt = -1;
    for (const Plot& p : broke.plots) if (p.state == State::Built) { someBuilt = p.id; break; }
    check(!demolish(broke, someBuilt, t), "no money, no demolition");

    std::printf("Streets\n");
    const double m0 = c.money;
    const int sid = addStreet(c, {{-60.0f, 0.0f}, {-60.0f, 200.0f}}, 6.0f, "", t);
    check(sid > 0, "a street added (" + c.streets.back().name + ")");
    check(std::fabs((m0 - c.money) - 200.0 * t.streetCostPerMetre) < 0.5, "paid by the metre");
    check(addStreet(broke, {{0.0f, 0.0f}, {0.0f, 500.0f}}, 6.0f, "", t) < 0, "not without the money");

    std::printf("Save and load\n");
    nlohmann::json j;
    save(c, j);
    City d;
    takeOver(d, {v.town}, {v.placed}, t);
    check(load(d, nlohmann::json::parse(j.dump()), t), "loads");
    check(d.plots.size() == c.plots.size(), "the same plots (" + std::to_string(d.plots.size()) + ")");
    check(d.day == c.day && std::fabs(d.money - c.money) < 0.01, "the same day and money");
    check(d.streets.size() == c.streets.size() && d.streets.back().name == c.streets.back().name, "the streets");
    check(d.plot(houseId) && d.plot(houseId)->state == State::Gone, "the pulled-down house stays gone");
    bool sameStates = true;
    for (const Plot& p : c.plots) {
        const Plot* q = d.plot(p.id);
        sameStates &= q && q->state == p.state && q->zone == p.zone &&
                      glm::length(q->lot.pos - p.lot.pos) < 1e-3f && q->lot.kind == p.lot.kind;
    }
    check(sameStates, "every plot as it was");
    recount(d, t);
    recount(c, t);
    check(d.stats.residents == c.stats.residents, "the same people");

    std::printf("Three years\n");
    bool finite = true, bounded = true;
    for (int d2 = 0; d2 < 3 * 365; ++d2) {
        if (d2 % 60 == 0) {   // the player zones a bit more now and then
            ix.sync(c, v.w);
            const glm::vec2 at(-300.0f + 120.0f * ((d2 / 60) % 3), 80.0f + 30.0f * ((d2 / 180) % 5));
            zone(c, v.w, candidates(c, v.w, ix, at, 70.0f, Zone::Low), Zone::Low, t);
            ix.sync(c, v.w);
            zone(c, v.w, candidates(c, v.w, ix, at + glm::vec2(40.0f, 0.0f), 50.0f, Zone::Commercial), Zone::Commercial, t);
        }
        stepDay(c, v.w, t);
        finite &= std::isfinite(c.money) && std::isfinite(c.demand.r) && std::isfinite(c.demand.c);
        bounded &= std::fabs(c.demand.r) <= 1.0f && std::fabs(c.demand.c) <= 1.0f && std::fabs(c.demand.i) <= 1.0f;
    }
    check(finite, "nothing becomes NaN");
    check(bounded, "the demand stays within -1..1");
    check(c.stats.residents > people0 * 2, "the town has grown (" + std::to_string(c.stats.residents) + " people)");
    std::printf("    %s: %d people, %d jobs (%d works), money %.0f, demand R %.2f C %.2f I %.2f\n",
                dateText(c.day, c.startYear).c_str(), c.stats.residents, c.stats.jobsC + c.stats.jobsI + c.stats.jobsS,
                c.stats.jobsI, c.money, c.demand.r, c.demand.c, c.demand.i);

    std::printf("Speed\n");
    City e = c;
    e.speed = 0;
    check(advance(e, v.w, t, 10.0) == 0, "paused: no day passes");
    e.speed = 1;
    const int n1 = advance(e, v.w, t, 4.0);
    e.speed = 3;
    e.dayClock = 0.0;
    const int n3 = advance(e, v.w, t, 1.0);
    check(n1 == 2 && n3 == 4, "speeds 1 and 3 (" + std::to_string(n1) + ", " + std::to_string(n3) + " days)");
    check(advance(e, v.w, t, 3600.0) <= 8, "a long frame is not a year");
}

// A real scene's towns, derived on flat ground and taken over: the numbers the
// game would start with, and a year of them.
int sceneReport(const char* file) {
    std::ifstream f(file);
    if (!f) { std::printf("cannot open %s\n", file); return 1; }
    nlohmann::json j;
    f >> j;
    std::vector<cityplan::Rule> towns;
    std::vector<std::vector<cityplan::Placed>> placed;
    std::vector<MaterialDef> mats;
    cityplan::Context ctx;
    ctx.groundAt = [](float, float) { return 0.0f; };
    for (const auto& tj : j["settings"]["towns"]["towns"]) {
        cityplan::Rule r;
        cityplan::load(tj, r);
        const cityplan::Palettes pal = cityplan::ensurePalettes(mats, r);
        placed.push_back(cityplan::derive(r, pal, ctx).placed);
        towns.push_back(std::move(r));
    }
    Tuning t;
    City c;
    takeOver(c, towns, placed, t);
    World w;
    w.groundAt = ctx.groundAt;
    // The towns' own streets (the roads between them are the county's).
    double roads = 0.0;
    for (const cityplan::Rule& r : towns)
        if (r.real)
            for (const cityplan::Street& s : r.real->streets)
                for (std::size_t k = 1; k < s.pts.size(); ++k) roads += glm::length(s.pts[k] - s.pts[k - 1]);
    c.roadMetres = roads;
    // The towns' streets as the game's roads, and where along them the most
    // plots could be zoned: places to try the game at.
    for (const cityplan::Rule& r : towns)
        if (r.real)
            for (const cityplan::Street& s : r.real->streets) {
                cityplan::RoadLine L;
                L.pts  = s.pts;
                L.half = 0.5f * s.width;
                L.name = s.name;
                w.roads.push_back(L);
            }
    w.roadsRevision = 1;
    {
        glm::vec2 mid(0.0f);
        int n = 0;
        for (const Plot& p : c.plots)
            if (p.town >= 0 && towns[static_cast<std::size_t>(p.town)].name == c.name) { mid += p.c; ++n; }
        mid /= std::max(n, 1);
        Index ix;
        ix.sync(c, w);
        struct Spot { glm::vec2 at; std::size_t n; };
        std::vector<Spot> spots;
        const auto t0 = std::chrono::steady_clock::now();
        int asked = 0;
        for (float x = mid.x - 1200.0f; x <= mid.x + 1200.0f; x += 100.0f)
            for (float z = mid.y - 1200.0f; z <= mid.y + 1200.0f; z += 100.0f) {
                const auto k = candidates(c, w, ix, {x, z}, 60.0f, Zone::Low);
                ++asked;
                if (!k.empty()) spots.push_back({{x, z}, k.size()});
            }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::sort(spots.begin(), spots.end(), [&](const Spot& a, const Spot& b) {
            return a.n != b.n ? a.n > b.n : glm::length(a.at - mid) < glm::length(b.at - mid);
        });
        std::printf("  %s's middle %.0f %.0f; %zu of %d brush spots offer plots (%.2f ms a spot); the best:",
                    c.name.c_str(), mid.x, mid.y, spots.size(), asked, ms / std::max(asked, 1));
        for (std::size_t i = 0; i < spots.size() && i < 8; ++i)
            std::printf(" (%.0f %.0f: %zu)", spots[i].at.x, spots[i].at.y, spots[i].n);
        std::printf("\n");
    }
    int zones[static_cast<int>(Zone::Count)] = {};
    int civics[civic::kKinds] = {};
    for (const Plot& p : c.plots) {
        ++zones[static_cast<int>(p.zone)];
        if (p.lot.civic >= 0) ++civics[p.lot.civic];
    }
    std::printf("%s: %zu plots (W %d, W+ %d, G %d, I %d, D %d), %.1f km of road\n", c.name.c_str(), c.plots.size(),
                zones[1], zones[2], zones[3], zones[4], zones[5], roads / 1000.0);
    std::printf("  public buildings:");
    for (int k = 0; k < civic::kKinds; ++k)
        if (civics[k]) std::printf(" %s %d", civic::kindName(static_cast<civic::Kind>(k)), civics[k]);
    std::printf("\n");
    auto report = [&](const char* when) {
        const Stats& s = c.stats;
        std::printf("  %-8s %s: %d people (%d homes), workers %d: %d here, %d commute, %d without; "
                    "jobs C %d/%d I %d/%d S %d/%d; demand R %.2f C %.2f I %.2f; money %.0f\n",
                    when, dateText(c.day, c.startYear).c_str(), s.residents, s.homes, s.workers, s.employed,
                    s.commuters, s.unemployed, s.jobsC, s.capC, s.jobsI, s.capI, s.jobsS, s.capS,
                    c.demand.r, c.demand.c, c.demand.i, c.money);
    };
    report("start");
    for (int d = 0; d < 31; ++d) stepDay(c, w, t);
    std::printf("  January: income %.0f (R %.0f C %.0f I %.0f), roads %.0f, services %.0f -> net %.0f\n",
                c.lastMonth.income(), c.lastMonth.taxR, c.lastMonth.taxC, c.lastMonth.taxI, c.lastMonth.roads,
                c.lastMonth.services, c.lastMonth.net());
    for (int d = 31; d < 365; ++d) stepDay(c, w, t);
    report("a year");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::string(argv[1]) == "--scene") return sceneReport(argv[2]);
    valleyChecks();
    std::printf("\n%s (%d failure%s)\n", g_fail ? "FAILED" : "all good", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
