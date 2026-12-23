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

    fs::remove_all(work, ec);
    std::cout << (failures == 0 ? "Script cache verification passed.\n" : "Script cache verification FAILED.\n");
    return failures == 0 ? 0 : 1;
}
