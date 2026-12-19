// Development-content gating test: the destruction laboratory (and any other map flagged "dev_only")
// must exist only in a development build.
//
//   devgatetest <repo_root>
//
// Layer 1 (registration): MapCatalog::scan with and without a dev content root, on synthetic trees
//          (including a stray dev_only map copied into maps/, and a normal map placed in the dev root).
// Layer 2 (the real game): Game::start() in "official" and "development" configuration, including the
//          command-line route (a dev_only world directory passed as the world to open).
// Layer 3 (the shipped files): the real maps/ folder contains no dev_only map, and dev_maps/ contains
//          only dev_only maps.
// Packaging (no dev_maps/ in the official package) is checked by tools/package/package_build.py.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/Log.h"
#include "game/Game.h"
#include "world/MapCatalog.h"

namespace fs = std::filesystem;
using namespace ag;

static int gFail = 0;
static void check(bool ok, const std::string& what, const std::string& detail = "") {
    std::printf("  %s: %s%s%s\n", ok ? "PASS" : "FAIL", what.c_str(), detail.empty() ? "" : "  ", detail.c_str());
    if (!ok) ++gFail;
}

static void writeMap(const fs::path& dir, const std::string& id, bool devOnly) {
    fs::create_directories(dir);
    std::ofstream f(dir / "map.json");
    f << "{ \"schema_version\": 1, \"id\": \"" << id << "\", \"display_name\": \"" << id
      << "\", \"description\": \"synthetic test map\", \"size_meters\": 512, \"spawn_pos\": [0, 5, 0]"
      << (devOnly ? ", \"dev_only\": true" : "") << " }\n";
}

static bool warned(const world::MapCatalog& c, const std::string& id, const std::string& phrase) {
    for (const auto& w : c.warnings()) if (w.find(id) != std::string::npos && w.find(phrase) != std::string::npos) return true;
    return false;
}

static bool listed(const world::MapCatalog& c, const std::string& id) {
    for (const auto& m : c.maps()) if (m.id == id) return true;
    return false;
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: devgatetest <repo_root>\n"); return 2; }
    const fs::path repo = argv[1];
    const fs::path tmp = fs::temp_directory_path() / "devgatetest_tree";
    std::error_code ec;
    fs::remove_all(tmp, ec);

    std::printf("[1] catalog registration (synthetic tree)\n");
    writeMap(tmp / "maps" / "city", "city", false);
    writeMap(tmp / "maps" / "stray_lab", "stray_lab", true);       // a dev_only map someone dropped into maps/
    writeMap(tmp / "dev_maps" / "lab", "lab", true);
    writeMap(tmp / "dev_maps" / "not_flagged", "not_flagged", false);   // in the dev root but not flagged
    {
        world::MapCatalog official;
        official.scan((tmp / "maps").string(), "", (tmp / "save").string());
        check(listed(official, "city"), "official: player map is listed");
        check(!listed(official, "lab") && official.find("lab") == nullptr, "official: lab is not registered (not listed, not found by id)");
        check(!listed(official, "stray_lab") && official.find("stray_lab") == nullptr, "official: stray dev_only map in maps/ is refused");
        check(warned(official, "stray_lab", "not registered"), "official: the refusal is the dev gate (not a parse error)");
        // even when the dev content root is passed as the *maps* root, an official scan must refuse it
        world::MapCatalog official2;
        official2.scan((tmp / "dev_maps").string(), "", (tmp / "save").string());
        check(official2.find("lab") == nullptr && warned(official2, "lab", "not registered"), "official: dev_maps/ scanned as a maps root still yields no lab (refused by the gate)");
    }
    {
        world::MapCatalog dev;
        dev.scan((tmp / "maps").string(), "", (tmp / "save").string(), (tmp / "dev_maps").string());
        check(listed(dev, "city"), "development: player map is listed");
        check(listed(dev, "lab") && dev.find("lab") != nullptr, "development: lab is registered");
        check(dev.find("lab") && dev.find("lab")->devOnly, "development: lab carries the dev_only flag");
        check(!listed(dev, "stray_lab"), "development: a stray dev_only map in maps/ is still refused (only the dev root counts)");
        check(!listed(dev, "not_flagged"), "development: an unflagged map in the dev root is refused");
        check(!dev.maps().empty() && dev.maps().back().id == "lab", "development: lab is listed last");
    }

    std::printf("[2] the real Game\n");
    const fs::path labDir = repo / "dev_maps" / "destruction_lab";
    if (!fs::exists(labDir / "map.json")) {
        check(false, "dev_maps/destruction_lab/map.json exists in the repository", labDir.string());
    } else {
        auto run = [&](bool devBuild, const std::string& worldArg, std::string& activeId, bool& labListed, bool& labFindable) {
            Game g;
            if (devBuild) g.setDevContentRoot((repo / "dev_maps").string());
            g.start(worldArg, (tmp / (devBuild ? "dev.ini" : "rel.ini")).string(), /*startLoader=*/false);
            activeId = g.activeMap().id;
            labListed = false;
            for (const auto& m : g.mapCatalog().maps()) if (m.id == "destruction_lab") labListed = true;
            labFindable = g.mapCatalog().find("destruction_lab") != nullptr;
        };
        std::string id; bool l, f;
        run(false, (repo / "maps" / "desert_base").string(), id, l, f);
        check(!l && !f, "official Game: lab not in the map list and not findable by id");
        run(false, labDir.string(), id, l, f);
        check(id != "destruction_lab" && !l && !f, "official Game: opening the lab directory by path is refused", "active map = '" + id + "'");
        run(true, (repo / "maps" / "desert_base").string(), id, l, f);
        check(l && f, "development Game: lab is listed and findable");
        check(id != "destruction_lab", "development Game: the default map is still a player map", "active map = '" + id + "'");
        run(true, labDir.string(), id, l, f);
        check(id == "destruction_lab", "development Game: the lab can be opened by path", "active map = '" + id + "'");
    }

    std::printf("[3] shipped files\n");
    {
        int devOnlyInMaps = 0, unflaggedInDev = 0, mapsSeen = 0, devSeen = 0;
        for (const auto& d : fs::directory_iterator(repo / "maps", ec)) {
            world::MapInfo mi; std::string err;
            if (d.is_directory() && world::parseMapJson((d.path() / "map.json").string(), mi, err)) { ++mapsSeen; if (mi.devOnly) ++devOnlyInMaps; }
        }
        for (const auto& d : fs::directory_iterator(repo / "dev_maps", ec)) {
            world::MapInfo mi; std::string err;
            if (d.is_directory() && world::parseMapJson((d.path() / "map.json").string(), mi, err)) { ++devSeen; if (!mi.devOnly) ++unflaggedInDev; }
        }
        check(mapsSeen > 0 && devOnlyInMaps == 0, "repo maps/: no dev_only map", std::to_string(mapsSeen) + " maps scanned");
        check(devSeen > 0 && unflaggedInDev == 0, "repo dev_maps/: every map is dev_only", std::to_string(devSeen) + " maps scanned");
    }

    fs::remove_all(tmp, ec);
    std::printf("\n=== devgatetest: %d failure(s) -> %s ===\n", gFail, gFail ? "FAILED" : "PASSED");
    return gFail ? 1 : 0;
}
