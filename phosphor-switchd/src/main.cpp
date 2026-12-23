// SPDX-License-Identifier: Apache-2.0
//
// phosphor-switchd: single owner of the switch model (ADR-0002).
//
//   phosphor-switchd --platform /usr/share/phosphor-switchd/platform.json
//                    --factory /usr/share/phosphor-switchd/factory-default.json
//                    --backend  /usr/share/phosphor-switchd/backend.json
//                    --state-dir /var/lib/phosphor-switchd
//                    [--hmac-key /run/switchd/config.key]
#include "backend_factory.hpp"
#include "dbus_service.hpp"
#include "logging_sink.hpp"
#include "switchcore/commit.hpp"
#include "switchcore/json.hpp"
#include "switchcore/reconcile.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <phosphor-logging/lg2.hpp>
#include <sdbusplus/asio/connection.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

using namespace switchcore;

namespace
{

std::optional<std::string> slurp(const std::filesystem::path& p)
{
    std::ifstream in(p, std::ios::binary);
    if (!in)
    {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

/// Re-arming timer; the callback runs on the io_context thread.
class Periodic
{
  public:
    Periodic(boost::asio::io_context& io, std::chrono::seconds period,
             std::function<void()> fn)
        : timer(io), period(period), fn(std::move(fn))
    {
        arm();
    }

  private:
    void arm()
    {
        timer.expires_after(period);
        timer.async_wait(
            [this](const boost::system::error_code& ec)
            {
                if (!ec)
                {
                    fn();
                    arm();
                }
            });
    }
    boost::asio::steady_timer timer;
    std::chrono::seconds period;
    std::function<void()> fn;
};

std::map<std::string, std::string> parseArgs(int argc, char** argv)
{
    std::map<std::string, std::string> args{
        {"--platform", SWITCHD_DATA_DIR "/platform.json"},
        {"--factory", SWITCHD_DATA_DIR "/factory-default.json"},
        {"--backend", SWITCHD_DATA_DIR "/backend.json"},
        {"--state-dir", SWITCHD_STATE_DIR},
        {"--hmac-key", ""},
    };
    for (int i = 1; i + 1 < argc; i += 2)
    {
        args[argv[i]] = argv[i + 1];
    }
    return args;
}

} // namespace

int main(int argc, char** argv)
{
    auto args = parseArgs(argc, argv);

    auto platformText = slurp(args["--platform"]);
    auto factoryText = slurp(args["--factory"]);
    auto backendText = slurp(args["--backend"]);
    if (!platformText || !factoryText || !backendText)
    {
        lg2::error("Missing platform, factory-default or backend file");
        return 1;
    }
    auto platform = parsePlatform(*platformText);
    auto factory = parseConfig(*factoryText);
    if (!platform || !factory)
    {
        lg2::error("Invalid platform or factory default: {ERR}", "ERR",
                   !platform ? platform.error().message
                             : factory.error().message);
        return 1;
    }
    auto backend = switchd::makeBackend(*backendText);
    if (!backend)
    {
        lg2::error("Backend: {ERR}", "ERR", backend.error().message);
        return 1;
    }
    if (auto s = (*backend)->init(*platform); !s)
    {
        lg2::error("Backend init: {ERR}", "ERR", s.error().message);
        return 1;
    }

    boost::asio::io_context io;
    auto conn = std::make_shared<sdbusplus::asio::connection>(io);

    const std::filesystem::path stateDir = args["--state-dir"];
    switchd::LoggingEventSink events(conn, stateDir / "audit.log");

    std::unique_ptr<Signer> signer;
    if (auto key = args["--hmac-key"].empty() ? std::nullopt
                                              : slurp(args["--hmac-key"]))
    {
        signer = std::make_unique<HmacSha256Signer>(
            std::vector<uint8_t>(key->begin(), key->end()));
    }
    else
    {
        lg2::warning("No configuration integrity key: using NullSigner. "
                     "Production images must provision one (ADR-0004).");
        signer = std::make_unique<NullSigner>();
    }
    FileConfigStore store(stateDir / "generations", *signer, 10, &events);

    SteadyClock clock;
    CommitEngine engine(**backend, store, *platform, clock, events);
    if (auto s = engine.start(*factory); !s)
    {
        // Keep running: the model is published and reconcile will retry.
        lg2::error("Initial reconcile incomplete: {ERR}", "ERR",
                   s.error().message);
    }

    conn->request_name(switchd::busName);
    switchd::DbusService service(conn, engine, store, **backend, events);

    (*backend)->subscribe(
        [&](const BackendEvent& e)
        {
            // Backend threads must not touch D-Bus objects directly.
            boost::asio::post(io, [&service, e] { service.onBackendEvent(e); });
        });

    Reconciler reconciler(**backend, engine.platform(), events);
    Periodic tick(
        io, std::chrono::seconds{1},
        [&]
        {
            const bool hadPending = engine.pending().has_value();
            engine.tick();
            if (hadPending && !engine.pending())
            {
                service.refresh(); // auto-rollback happened
            }
            if (engine.needsReconcile())
            {
                if (reconciler.periodic(engine.running(), DriftPolicy::Revert))
                {
                    engine.clearNeedsReconcile();
                }
            }
        });
    Periodic poll(io, std::chrono::seconds{10}, [&] { service.pollState(); });
    Periodic drift(
        io, std::chrono::seconds{60}, [&]
        { (void)reconciler.periodic(engine.running(), DriftPolicy::Revert); });

    lg2::info("phosphor-switchd ready: backend={BE} generation={GEN}", "BE",
              (*backend)->name(), "GEN", engine.running().generation);
    io.run();
    return 0;
}
