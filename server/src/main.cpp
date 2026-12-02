// blockclash-server: edge gateway + authoritative match worker.
#include "Config.h"
#include "Log.h"
#include "NestClient.h"
#include "Server.h"
#include <QCoreApplication>
#include <QTimer>
#include <atomic>
#include <csignal>
#include <cstdio>
#ifdef Q_OS_WIN
#include <windows.h>
#include <timeapi.h>
#endif

namespace {
std::atomic<int> g_signal{0};
std::atomic<int> g_hup{0};
extern "C" void onSignal(int sig) { g_signal.store(sig); }
#ifdef SIGHUP
extern "C" void onHup(int) { g_hup.store(1); }
#endif
#ifdef Q_OS_WIN
BOOL WINAPI onConsoleCtrl(DWORD type) {
    g_signal.store(static_cast<int>(type) + 100);
    return TRUE;  // handled; the main loop shuts down gracefully
}
#endif
}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("blockclash-server"));
    bcs::Log::installQtMessageHandler();
    bcs::Config cfg;
    QString err;
    bool help = false;
    if (!bcs::Config::load(app.arguments(), QProcessEnvironment::systemEnvironment(), &cfg, &err, &help)) {
        bcs::logError("config_error", {{QStringLiteral("error"), err}});
        return 2;
    }
    if (help) {
        fputs(bcs::Config::helpText().toLocal8Bit().constData(), stdout);
        return 0;
    }
    bcs::LogLevel lvl;
    if (bcs::Log::parseLevel(cfg.logLevel, &lvl)) bcs::Log::setLevel(lvl);
    const QString v = cfg.validate();
    if (!v.isEmpty()) {
        bcs::logError("config_invalid", {{QStringLiteral("error"), v}});
        return 2;
    }
    bcs::INestClient* nest = nullptr;
    if (cfg.nestMock) {
        bcs::logWarn("nest_mock", {{QStringLiteral("msg"), QStringLiteral("in-memory backend: data is not persisted")}});
        nest = new bcs::MockNestClient(&app);
    } else {
        nest = new bcs::HttpNestClient(cfg.nestUrl, cfg.nestToken, cfg.nestTimeoutMs, &app);
    }
    bcs::Server server(cfg, nest);
    if (!server.start(&err)) {
        bcs::logError("start_failed", {{QStringLiteral("error"), err}});
        return 1;
    }
#ifdef Q_OS_WIN
    timeBeginPeriod(1);  // 1 ms scheduler granularity for the 60 Hz match loop (default ~15.6 ms)
    {
        // Windows 11 may ignore timeBeginPeriod for a windowless background process and EcoQoS
        // may slow it down; opt out of both so the request above is honoured (I-9). Best effort:
        // older Windows rejects the call and keeps the classic behaviour.
        PROCESS_POWER_THROTTLING_STATE pt{};
        pt.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
        pt.StateMask = 0;
        if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof pt))
            bcs::logInfo("power_throttling_optout_unavailable", {{QStringLiteral("error"), static_cast<qint64>(GetLastError())}});
    }
#endif
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
#ifdef SIGHUP
    std::signal(SIGHUP, onHup);   // TLS certificate reload (I-11)
#endif
#ifdef Q_OS_WIN
    SetConsoleCtrlHandler(onConsoleCtrl, TRUE);
#endif
    QTimer poll;
    poll.setInterval(100);
    QObject::connect(&poll, &QTimer::timeout, &app, [&]() {
        if (g_hup.exchange(0)) server.reloadTls(QStringLiteral("sighup"));
        const int sig = g_signal.exchange(0);
        if (!sig) return;
        if (server.draining()) {
            bcs::logWarn("shutdown_forced", {{QStringLiteral("signal"), sig}});
            QCoreApplication::exit(3);
            return;
        }
        bcs::logInfo("signal", {{QStringLiteral("signal"), sig}});
        server.beginShutdown();
    });
    poll.start();
    QObject::connect(&server, &bcs::Server::shutdownComplete, &app, []() { QCoreApplication::exit(0); });
    const int rc = app.exec();
#ifdef Q_OS_WIN
    timeEndPeriod(1);  // pair with timeBeginPeriod (I-9)
#endif
    return rc;
}
