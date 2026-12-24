// The FRust language test corpus, run in the embedded environment: sources go in as text, through the compiler
// library and the plug-in host, in this process. Nothing runs the standalone compiler.
//
//   DjehutiSuiteFrustCorpusTest <corpus dir> [--record]
//
// <corpus dir> holds
//   test_*.frust            programs with a zero-argument `main` (the old command-line tests)
//   wrong_programs.txt      many small wrong programs, each starting with `=== name`; none may crash the compiler
//   embedded_expected.txt   one line per test_*.frust: `name | compile_error` , `name | panic` or `name | value <v>`
//                           (v is the value main returns, or the numbers frust_print_f64 printed, space-joined,
//                           then `=>` and main's value when it has one); `--record` prints the observed lines.
// Exit code 0 = every expectation held.

#include "creation/frust/PanicGuard.h"
#include "creation/frust/PluginRuntime.h"

#include <CompilerApi.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using creation::frust::PluginRuntime;

namespace
{
std::string printed;

extern "C" double corpus_print_f64(double v)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    if (! printed.empty()) printed += " ";
    printed += buf;
    return v;
}

std::string readFile(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

::frust::CompileRequest requestFor(const std::string& name, const std::string& text)
{
    ::frust::CompileRequest request;
    request.sources.push_back({ name, text });
    return request;
}

std::string number(double v)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

// Runs one program and returns its observed outcome line (the part after `name | `).
std::string observe(PluginRuntime& runtime, const std::string& name, const std::string& source)
{
    std::smatch m;
    // The program's entry: a zero-argument `main`, or else the function marked `entry`.
    static const std::regex mainRe(R"((?:^|\n)\s*(?:entry\s+)?fn\s+(main)\s*\(\s*\)\s*(?:->\s*([A-Za-z0-9_]+))?)");
    static const std::regex entryRe(R"((?:^|\n)\s*entry\s+fn\s+([A-Za-z0-9_]+)\s*\(\s*\)\s*(?:->\s*([A-Za-z0-9_]+))?)");
    std::string ret, entryName;
    if (std::regex_search(source, m, mainRe) || std::regex_search(source, m, entryRe)) { entryName = m[1].str(); ret = m[2].matched ? m[2].str() : ""; }
    else return "compile_error"; // no entry at all

    std::string error;
    const std::string key = "corpus";
    printed.clear();
    if (! runtime.loadSource(key, requestFor(name + ".frust", "manifest \"{\\\"name\\\":\\\"corpus_test\\\",\\\"version\\\":\\\"0.1.0\\\",\\\"description\\\":\\\"corpus\\\"}\"; " + source), error)) return "compile_error";
    void* fn = runtime.getFunction(key, entryName.c_str());
    if (fn == nullptr) { runtime.unload(key); return "compile_error"; }

    std::string value;
    auto fault = creation::frust::RunGuarded(name, [&] {
        if (ret == "i64" || ret == "i32" || ret == "bool") value = std::to_string(reinterpret_cast<std::int64_t (*)()>(fn)());
        else if (ret == "f64") value = number(reinterpret_cast<double (*)()>(fn)());
        else if (ret == "f32") value = number(reinterpret_cast<float (*)()>(fn)());
        else { reinterpret_cast<void (*)()>(fn)(); }
    });
    runtime.unload(key);
    if (fault) return "panic";
    std::string line = "value " + printed;
    if (! value.empty()) line += (printed.empty() ? "" : " => ") + value;
    return line;
}

int wrongPrograms(const fs::path& file)
{
    std::vector<std::pair<std::string, std::string>> programs;
    std::string name, body;
    std::istringstream in(readFile(file));
    for (std::string line; std::getline(in, line);)
    {
        if (! line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("=== ", 0) == 0)
        {
            if (! name.empty()) programs.push_back({ name, body });
            name = line.substr(4);
            body.clear();
        }
        else body += line + "\n";
    }
    if (! name.empty()) programs.push_back({ name, body });

    int bad = 0, errors = 0;
    for (const auto& [n, text] : programs)
    {
        // Check only: the compiler must answer with success or ordinary diagnostics, never crash or hang.
        auto request = requestFor(n + ".frust", text);
        request.emitObject = false;
        const auto result = ::frust::Compile(request);
        if (! result.ok) ++errors;
        if (! result.ok && result.diagnostics.empty())
        {
            std::cout << "FAIL  " << n << ": failed without a diagnostic\n";
            ++bad;
        }
    }
    std::cout << (bad == 0 ? "PASS" : "FAIL") << "  wrong_programs: " << programs.size() << " programs, " << errors
              << " rejected with diagnostics, " << bad << " misbehaved\n";
    return bad;
}
}

int main(int argc, char** argv)
{
    if (argc < 2) { std::cout << "usage: DjehutiSuiteFrustCorpusTest <corpus dir> [--record]\n"; return 2; }
    const fs::path dir = argv[1];
    const bool record = argc > 2 && std::string(argv[2]) == "--record";

    creation::frust::InstallPanicSupport();
    PluginRuntime runtime("frust-corpus-test");
    runtime.registerHostFunction("frust_print_f64", reinterpret_cast<void*>(&corpus_print_f64));
    runtime.registerHostFunction("print_f64", reinterpret_cast<void*>(&corpus_print_f64));

    std::map<std::string, std::string> expected;
    {
        std::istringstream in(readFile(dir / "embedded_expected.txt"));
        for (std::string line; std::getline(in, line);)
        {
            if (! line.empty() && line.back() == '\r') line.pop_back();
            const auto bar = line.find(" | ");
            if (bar != std::string::npos) expected[line.substr(0, bar)] = line.substr(bar + 3);
        }
    }

    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(dir))
        if (e.path().extension() == ".frust" && e.path().filename().string().rfind("test_", 0) == 0) files.push_back(e.path());
    std::sort(files.begin(), files.end());

    int failures = 0;
    for (const auto& f : files)
    {
        const auto name = f.stem().string();
        const auto got = observe(runtime, name, readFile(f));
        if (record) { std::cout << name << " | " << got << "\n"; continue; }
        const auto it = expected.find(name);
        const bool ok = it != expected.end() && it->second == got;
        std::cout << (ok ? "PASS  " : "FAIL  ") << name << (ok ? "" : "  expected [" + (it == expected.end() ? std::string("none") : it->second) + "] got [" + got + "]") << "\n";
        if (! ok) ++failures;
    }
    if (! record)
    {
        const auto wrong = dir / "wrong_programs.txt";
        if (fs::exists(wrong)) failures += wrongPrograms(wrong);
        std::cout << (failures == 0 ? "ALL PASS" : "FAILURES: " + std::to_string(failures)) << "\n";
    }
    return failures == 0 ? 0 : 1;
}
