// Persistent FRust compilation cache verification. One executable, two roles:
//   ScriptCacheSmoke                      driver: runs several separate-process sessions against one cache folder
//   ScriptCacheSmoke --session <dir>      one application session: loads two plugins, prints counts and timings
// Covers cold/warm sessions, unchanged reuse, selective invalidation (edited script, edited shared sibling),
// and recovery from truncated, bit-damaged and incompatible cache files. Counts are printed so they can be recorded.
#include <creation/frust/PluginRuntime.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
struct SessionResult
{
    bool ok = false;
    long long a = 0, b = 0;
    unsigned long long compiles = 0, disk = 0, mem = 0, rejected = 0, stores = 0;
    double ms = 0;
};

void writeFile(const fs::path& p, const std::string& text)
{
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string plugin(const char* name, const char* body, bool useHelper)
{
    std::ostringstream s;
    s << "manifest \"{\\\"name\\\":\\\"" << name << "\\\",\\\"version\\\":\\\"0.1.0\\\",\\\"description\\\":\\\"cache smoke\\\","
      << "\\\"entryPoints\\\":[\\\"on_event\\\"],\\\"intendedApplications\\\":[\\\"creation-engine\\\"]}\";\n";
    if (useHelper) s << "use self::helper;\n";
    s << "\npub fn on_event(id: i64, argument: i64) -> i64 = {\n    " << body << "\n}\n";
    return s.str();
}

int runSession(const fs::path& work)
{
    const auto cacheDir = (work / "cache").string();
#ifdef _WIN32
    _putenv_s("FRUST_JIT_CACHE_DIR", cacheDir.c_str());
    _putenv_s("FRUST_JIT_CACHE", "1");
#else
    setenv("FRUST_JIT_CACHE_DIR", cacheDir.c_str(), 1);
#endif
    const auto t0 = std::chrono::steady_clock::now();
    creation::frust::PluginRuntime runtime("creation-engine");
    std::string error;
    if (!runtime.load("a", (work / "scripts" / "a.frust").string(), error)
        || !runtime.load("b", (work / "scripts" / "b.frust").string(), error))
    {
        std::cout << "SESSION FAIL load: " << error << '\n';
        return 1;
    }
    const auto t1 = std::chrono::steady_clock::now();
    const auto a = runtime.callEvent("a", 3, 7);
    const auto b = runtime.callEvent("b", 3, 7);
    unsigned long long c = 0, d = 0, m = 0, r = 0, s = 0;
    frust_plugin_host_cache_stats(&c, &d, &m, &r, &s);
    std::cout << "SESSION a=" << a << " b=" << b << " compiles=" << c << " disk=" << d << " mem=" << m
              << " rejected=" << r << " stores=" << s << " ms="
              << std::chrono::duration<double, std::milli>(t1 - t0).count() << '\n';
    return 0;
}

// One session that loads both scripts (so their entries are live and refreshed) and then runs one reclamation pass.
int runReclaimSession(const fs::path& work, unsigned long long maxBytes, unsigned long long maxAgeSeconds, unsigned long long grace)
{
    const auto cacheDir = (work / "cache").string();
#ifdef _WIN32
    _putenv_s("FRUST_JIT_CACHE_DIR", cacheDir.c_str());
    _putenv_s("FRUST_JIT_CACHE", "1");
    _putenv_s("FRUST_JIT_CACHE_MAINTENANCE", "0");   // the test drives the pass explicitly
#else
    setenv("FRUST_JIT_CACHE_DIR", cacheDir.c_str(), 1);
    setenv("FRUST_JIT_CACHE_MAINTENANCE", "0", 1);
#endif
    creation::frust::PluginRuntime runtime("creation-engine");
    std::string error;
    if (!runtime.load("a", (work / "scripts" / "a.frust").string(), error)
        || !runtime.load("b", (work / "scripts" / "b.frust").string(), error))
    {
        std::cout << "SESSION FAIL load: " << error << '\n';
        return 1;
    }
    unsigned long long re = 0, rb = 0, ke = 0, kb = 0, c = 0, d = 0, m = 0, r = 0, st = 0;
    const auto t0 = std::chrono::steady_clock::now();
    frust_plugin_host_cache_reclaim(maxBytes, maxAgeSeconds, grace, &re, &rb, &ke, &kb);
    const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    frust_plugin_host_cache_stats(&c, &d, &m, &r, &st);
    std::cout << "RECLAIM removed=" << re << " removedBytes=" << rb << " kept=" << ke << " keptBytes=" << kb
              << " compiles=" << c << " ms=" << ms << '\n';
    return 0;
}

std::string runReclaim(const fs::path& exe, const fs::path& work, unsigned long long maxBytes, unsigned long long maxAge, unsigned long long grace)
{
    const auto log = work / "reclaim.log";
    std::error_code ec;
    fs::remove(log, ec);
    const std::string cmd = "\"\"" + exe.string() + "\" --reclaim \"" + work.string() + "\" " + std::to_string(maxBytes) + " "
                            + std::to_string(maxAge) + " " + std::to_string(grace) + " > \"" + log.string() + "\" 2>&1\"";
    std::system(cmd.c_str());
    std::ifstream in(log);
    std::string line, last;
    while (std::getline(in, line)) if (line.rfind("RECLAIM", 0) == 0 || line.rfind("SESSION FAIL", 0) == 0) last = line;
    std::cout << "  " << last << '\n';
    return last;
}

long long field(const std::string& line, const char* key)
{
    auto p = line.find(std::string(key) + "=");
    return p == std::string::npos ? -1 : std::atoll(line.c_str() + p + std::strlen(key) + 1);
}

// Gives a planted file an old modification time.
void age(const fs::path& p, int days)
{
    std::error_code ec;
    fs::last_write_time(p, fs::file_time_type::clock::now() - std::chrono::hours(24 * days), ec);
}

SessionResult runChild(const fs::path& exe, const fs::path& work, const char* label)
{
    const auto log = work / "session.log";
    std::error_code ec;
    fs::remove(log, ec);
    const std::string cmd = "\"\"" + exe.string() + "\" --session \"" + work.string() + "\" > \"" + log.string() + "\" 2>&1\"";
    std::system(cmd.c_str());
    std::ifstream in(log);
    std::string line, last;
    while (std::getline(in, line)) if (line.rfind("SESSION", 0) == 0) last = line;
    SessionResult r;
    if (last.empty() || last.find("a=") == std::string::npos) { std::cout << label << ": FAILED (" << last << ")\n"; return r; }
    auto grab = [&](const char* key) { auto p = last.find(std::string(key) + "="); return p == std::string::npos ? 0.0 : std::atof(last.c_str() + p + std::strlen(key) + 1); };
    r.ok = true;
    r.a = static_cast<long long>(grab("a")); r.b = static_cast<long long>(grab("b"));
    r.compiles = static_cast<unsigned long long>(grab("compiles")); r.disk = static_cast<unsigned long long>(grab("disk"));
    r.mem = static_cast<unsigned long long>(grab("mem")); r.rejected = static_cast<unsigned long long>(grab("rejected"));
    r.stores = static_cast<unsigned long long>(grab("stores")); r.ms = grab("ms");
    std::cout << label << ": a=" << r.a << " b=" << r.b << " compiles=" << r.compiles << " diskHits=" << r.disk
              << " rejected=" << r.rejected << " stores=" << r.stores << " loadMs=" << r.ms << '\n';
    return r;
}

int failures = 0;
void expect(bool cond, const char* what)
{
    if (!cond) { std::cout << "  FAIL: " << what << '\n'; ++failures; }
}

std::vector<fs::path> files(const fs::path& dir, const char* ext)
{
    std::vector<fs::path> out;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec)) if (e.path().extension() == ext) out.push_back(e.path());
    return out;
}
}

int main(int argc, char** argv)
{
    if (argc >= 3 && std::string(argv[1]) == "--session") return runSession(argv[2]);
    if (argc >= 6 && std::string(argv[1]) == "--reclaim")
        return runReclaimSession(argv[2], std::strtoull(argv[3], nullptr, 10), std::strtoull(argv[4], nullptr, 10), std::strtoull(argv[5], nullptr, 10));

    const fs::path exe = fs::absolute(argv[0]);
    const fs::path work = exe.parent_path() / "script_cache_work";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work / "scripts");
    writeFile(work / "scripts" / "helper.frust", "pub fn helper_value() -> i64 = {\n    1000\n}\n");
    writeFile(work / "scripts" / "a.frust", plugin("cache_a", "id * 100 + argument + helper_value()", true));
    writeFile(work / "scripts" / "b.frust", plugin("cache_b", "id * 10 + argument", false));
    const fs::path cache = work / "cache";

    std::cout << "== cold session\n";
    auto s = runChild(exe, work, "cold");
    expect(s.ok && s.a == 1307 && s.b == 37, "cold results");
    expect(s.compiles == 2 && s.disk == 0, "cold compiles both scripts");

    std::cout << "== warm session (unchanged scripts)\n";
    s = runChild(exe, work, "warm");
    expect(s.ok && s.a == 1307 && s.b == 37, "warm results identical");
    expect(s.compiles == 0 && s.disk == 2, "warm reuses both compiled scripts");

    std::cout << "== edit script b only\n";
    writeFile(work / "scripts" / "b.frust", plugin("cache_b", "id * 10 + argument + 1", false));
    s = runChild(exe, work, "edit-b");
    expect(s.ok && s.a == 1307 && s.b == 38, "edited script takes effect");
    expect(s.compiles == 1 && s.disk == 1, "only the edited script recompiles");

    std::cout << "== edit shared dependency (helper)\n";
    writeFile(work / "scripts" / "helper.frust", "pub fn helper_value() -> i64 = {\n    2000\n}\n");
    s = runChild(exe, work, "edit-helper");
    expect(s.ok && s.a == 2307 && s.b == 38, "dependent picks up new helper");
    expect(s.compiles == 1 && s.disk == 1, "only the dependent recompiles; the independent script is reused");

    std::cout << "== truncated + bit-damaged cache objects\n";
    auto objs = files(cache, ".fobj");
    expect(objs.size() >= 2, "cache holds objects");
    for (size_t i = 0; i < objs.size(); ++i)
    {
        std::ifstream in(objs[i], std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        if (i % 2 == 0) bytes.resize(bytes.size() / 2);                 // truncation
        else if (!bytes.empty()) bytes[bytes.size() / 2] ^= 0x5A;        // same-size damage
        writeFile(objs[i], bytes);
    }
    s = runChild(exe, work, "corrupt-objects");
    expect(s.ok && s.a == 2307 && s.b == 38, "load survives damaged cache with correct results");
    expect(s.rejected >= 2 && s.compiles == 2, "damaged entries rejected and recompiled");

    std::cout << "== incompatible metadata\n";
    for (auto& m : files(cache, ".json")) writeFile(m, "{\"version\": 99, \"manifest\": \"x\"}");
    s = runChild(exe, work, "incompatible-meta");
    expect(s.ok && s.a == 2307 && s.b == 38, "load survives incompatible metadata");
    expect(s.rejected >= 2 && s.compiles == 2, "incompatible entries rejected and recompiled");

    std::cout << "== warm after repair\n";
    s = runChild(exe, work, "warm-after-repair");
    expect(s.ok && s.compiles == 0 && s.disk == 2, "cache healed: zero compiles");


    // ---- Orphan reclamation ------------------------------------------------------------------------------------------
    std::cout << "== reclaim: orphans, legacy, half-written, stray temp; live and fresh entries survive\n";
    {
        // The earlier edits left superseded entries behind (the whole point of reclamation); clear them so the counts below are exact.
        for (auto& o : files(cache, ".fobj")) { auto m = o; m.replace_extension(".fmeta.json"); age(o, 2); age(m, 2); }
        const auto cleanup = runReclaim(exe, work, 0, 24 * 3600, 600);
        expect(field(cleanup, "removed") >= 1 && field(cleanup, "kept") == 2, "edit-orphaned entries are reclaimed, the two current ones kept");
        expect(field(cleanup, "compiles") == 0, "cleanup triggered no compile");
        const auto liveObjs = files(cache, ".fobj");
        expect(liveObjs.size() == 2, "two live entries before planting");
        const auto liveMetaPath = [&](const fs::path& obj) { auto m = obj; m.replace_extension(".fmeta.json"); return m; };
        auto plant = [&](const std::string& key, bool meta, bool obj, int ageDays) {
            if (meta) { auto m = cache / (key + ".fmeta.json"); fs::copy_file(liveMetaPath(liveObjs[0]), m, fs::copy_options::overwrite_existing); age(m, ageDays); }
            if (obj) { auto o = cache / (key + ".fobj"); fs::copy_file(liveObjs[0], o, fs::copy_options::overwrite_existing); age(o, ageDays); }
        };
        plant("v2_orphan_old_a", true, true, 60);       // unused 60 days: orphan
        plant("v2_orphan_old_b", true, true, 45);       // orphan
        plant("v1_legacy_format", true, true, 2);       // legacy key format, past grace
        plant("v2_half_written", false, true, 2);       // object without metadata
        plant("v2_orphan_fresh", true, true, 0);        // fresh: inside the grace period, must survive
        writeFile(cache / "v2_stray.fobj.tmp", "partial"); age(cache / "v2_stray.fobj.tmp", 1);
        const auto before = files(cache, ".fobj").size();
        expect(before == 7, "planted entries present");
        const auto line = runReclaim(exe, work, 0, 30ull * 24 * 3600, 600);
        expect(field(line, "removed") == 4, "four orphans removed (two old, one legacy, one half-written)");
        expect(field(line, "kept") == 3, "two live entries plus the fresh orphan kept");
        expect(field(line, "compiles") == 0, "maintenance triggered no compile");
        expect(!fs::exists(cache / "v2_stray.fobj.tmp"), "abandoned temp file removed");
        expect(fs::exists(cache / "v2_orphan_fresh.fobj"), "fresh orphan inside grace period kept");
        s = runChild(exe, work, "warm-after-reclaim");
        expect(s.ok && s.compiles == 0 && s.disk == 2, "valid entries intact: zero compiles after reclamation");
    }

    std::cout << "== reclaim: size cap evicts least recently used, never live or fresh\n";
    {
        for (int i = 0; i < 3; ++i)
        {
            const std::string key = "v2_lru_" + std::to_string(i);
            const auto objs2 = files(cache, ".fobj");
            fs::path src;
            for (auto& o : objs2) if (o.filename().string().rfind("v2_lru", 0) != 0 && o.filename().string().rfind("v2_orphan", 0) != 0) { src = o; break; }
            auto srcMeta = src; srcMeta.replace_extension(".fmeta.json");
            fs::copy_file(src, cache / (key + ".fobj"), fs::copy_options::overwrite_existing);
            fs::copy_file(srcMeta, cache / (key + ".fmeta.json"), fs::copy_options::overwrite_existing);
            age(cache / (key + ".fobj"), 5 + i);
            age(cache / (key + ".fmeta.json"), 5 + i);
        }
        const auto line = runReclaim(exe, work, 1, 30ull * 24 * 3600, 600);   // cap of one byte: everything evictable goes
        expect(field(line, "removed") == 3, "three least recently used entries evicted");
        expect(fs::exists(cache / "v2_orphan_fresh.fobj"), "fresh entry survives the size cap");
        s = runChild(exe, work, "warm-after-evict");
        expect(s.ok && s.compiles == 0 && s.disk == 2, "live entries survive the size cap: zero compiles");
    }

    std::cout << "== reclaim: an old entry that is in use is kept and refreshed\n";
    {
        for (auto& o : files(cache, ".fobj")) { auto m = o; m.replace_extension(".fmeta.json"); age(o, 90); age(m, 90); }
        const auto line = runReclaim(exe, work, 0, 30ull * 24 * 3600, 600);
        expect(field(line, "kept") >= 2, "in-use entries kept despite age");
        s = runChild(exe, work, "warm-after-old-live");
        expect(s.ok && s.compiles == 0 && s.disk == 2, "in-use entries intact: zero compiles");
    }

    std::cout << "== reclaim: edited script leaves an orphan that ages out\n";
    {
        for (auto& o : files(cache, ".fobj")) { auto m = o; m.replace_extension(".fmeta.json"); age(o, 40); age(m, 40); }
        writeFile(work / "scripts" / "b.frust", plugin("cache_b", "id * 10 + argument + 2", false));
        s = runChild(exe, work, "edit-b-again");
        expect(s.ok && s.compiles == 1 && s.disk == 1, "edited script recompiles once; unchanged one is reused (and its entry refreshed)");
        const auto orphansBefore = files(cache, ".fobj").size();
        expect(orphansBefore == 3, "superseded entry is still on disk before maintenance");
        const auto line = runReclaim(exe, work, 0, 30ull * 24 * 3600, 600);
        expect(field(line, "removed") == 1, "exactly the superseded entry is reclaimed");
        expect(files(cache, ".fobj").size() < orphansBefore, "cache shrank");
        s = runChild(exe, work, "warm-after-final-reclaim");
        expect(s.ok && s.compiles == 0 && s.disk == 2, "current entries intact: zero compiles");
    }

    fs::remove_all(work, ec);
    std::cout << (failures == 0 ? "Script cache verification passed.\n" : "Script cache verification FAILED.\n");
    return failures == 0 ? 0 : 1;
}
