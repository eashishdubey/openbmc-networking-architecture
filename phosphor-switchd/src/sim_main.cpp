// SPDX-License-Identifier: Apache-2.0
//
// switchd-sim: the commit pipeline on a developer machine, no BMC needed.
//
//   switchd-sim validate <platform.json> <running.json> <candidate.json>
//   switchd-sim plan     <platform.json> <running.json> <candidate.json>
//   switchd-sim commit   <platform.json> <state-dir> <candidate.json> [--force]
//
// Uses the fake backend with full capabilities. Exit code 0 = success,
// 1 = validation/commit failure, 2 = usage or I/O error. tools/swcfg.py
// and the Python system tests drive it.
#include "switchbe/fake_backend.hpp"
#include "switchcore/commit.hpp"
#include "switchcore/json.hpp"
#include "switchcore/planner.hpp"
#include "switchcore/validator.hpp"

#include <fstream>
#include <iostream>
#include <cstdio>
#include <format>
#include <sstream>

using namespace switchcore;

namespace
{

// std::println needs GCC 14; OpenBMC's scarthgap toolchain is GCC 13.
template <typename... Args>
void println(std::FILE* f, std::format_string<Args...> fmt, Args&&... args)
{
    std::fputs((std::format(fmt, std::forward<Args>(args)...) + "\n").c_str(),
               f);
}
template <typename... Args>
void println(std::format_string<Args...> fmt, Args&&... args)
{
    println(stdout, fmt, std::forward<Args>(args)...);
}

std::optional<std::string> slurp(const char* path)
{
    std::ifstream in(path);
    if (!in)
    {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int usage()
{
    println(stderr, "usage: switchd-sim validate|plan <platform> "
                         "<running> <candidate>\n"
                         "       switchd-sim commit <platform> <state-dir> "
                         "<candidate> [--force]");
    return 2;
}

void printDiagnostics(const std::vector<Diagnostic>& diags)
{
    for (const auto& d : diags)
    {
        println("{} {} {}: {}",
                     d.level == Diagnostic::Level::Error ? "ERROR" : "WARN ",
                     d.messageId, d.path, d.message);
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 5 && argc != 6)
    {
        return usage();
    }
    const std::string cmd = argv[1];
    auto platformText = slurp(argv[2]);
    auto candidateText = slurp(argv[4]);
    if (!platformText || !candidateText)
    {
        println(stderr, "cannot read input files");
        return 2;
    }
    auto platform = parsePlatform(*platformText);
    auto candidate = parseConfig(*candidateText);
    if (!platform || !candidate)
    {
        println(stderr, "parse error: {}",
                     !platform ? platform.error().message
                               : candidate.error().message);
        return 2;
    }
    switchbe::FakeBackend backend;

    if (cmd == "validate" || cmd == "plan")
    {
        auto runningText = slurp(argv[3]);
        auto running = runningText ? parseConfig(*runningText)
                                   : Result<SwitchConfig>(SwitchConfig{});
        if (!running)
        {
            println(stderr, "parse error: {}", running.error().message);
            return 2;
        }
        auto vr = validate(*candidate, *running, *platform,
                           backend.capabilities());
        printDiagnostics(vr.diagnostics);
        if (cmd == "plan" && vr.ok())
        {
            for (const auto& op : makePlan(*running, *candidate, *platform))
            {
                println("{}", describe(op));
            }
        }
        if (vr.requiresConfirm())
        {
            println("NOTE  commit must be confirmed (touches protected "
                         "objects or uplinks)");
        }
        return vr.ok() ? 0 : 1;
    }
    if (cmd == "commit")
    {
        NullSigner signer;
        FileConfigStore store(argv[3], signer);
        SteadyClock clock;
        RecordingEventSink events;
        CommitEngine engine(backend, store, *platform, clock, events);
        if (auto s = engine.start(SwitchConfig{}); !s)
        {
            println(stderr, "start: {}", s.error().message);
            return 1;
        }
        const bool force = argc > 5 && std::string_view(argv[5]) == "--force";
        auto r = engine.commit(*candidate,
                               {.user = "sim", .source = "cli", .force = force});
        if (!r)
        {
            println("FAILED {}: {}", r.error().messageId,
                         r.error().message);
            printDiagnostics(r.error().diagnostics);
            return 1;
        }
        println("generation={} operations={} pendingConfirm={}",
                     r->generation, r->operations, r->pendingConfirm);
        return 0;
    }
    return usage();
}
