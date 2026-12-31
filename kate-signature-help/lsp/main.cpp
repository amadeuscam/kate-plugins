#include "lsp_bridge_core.h"

#include <QCoreApplication>
#include <QSocketNotifier>

#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

namespace {

int g_sigPipe[2] = {-1, -1};

void handlePosixSignal(int)
{
    if (g_sigPipe[1] >= 0) {
        const char b = 1;
        const ssize_t ignored = ::write(g_sigPipe[1], &b, 1);
        (void)ignored;
    }
}

void printUsage()
{
    std::fprintf(stderr,
                 "Usage:\n"
                 "  kate-lsp-bridge [--quiet-server] <lsp-command> [args...]\n"
                 "  kate-lsp-bridge [--quiet-server] --ty-ruff\n"
                 "  kate-lsp-bridge [--quiet-server] --mux -- <cmd1...> -- <cmd2...> [-- <cmd3...>]\n");
}

} // namespace

int main(int argc, char **argv)
{
    ::signal(SIGPIPE, SIG_IGN);

    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments().mid(1);
    if (args.isEmpty()) {
        printUsage();
        return 2;
    }

    bool quietServer = false;
    bool tyRuff = false;
    bool muxMode = false;
    int idx = 0;
    while (idx < args.size()) {
        const QString &a = args.at(idx);
        if (a == QLatin1String("--quiet-server")) {
            quietServer = true;
            ++idx;
        } else if (a == QLatin1String("--ty-ruff")) {
            tyRuff = true;
            ++idx;
            break;
        } else if (a == QLatin1String("--mux")) {
            muxMode = true;
            ++idx;
            break;
        } else if (a == QLatin1String("-h") || a == QLatin1String("--help")) {
            printUsage();
            return 0;
        } else {
            break;
        }
    }

    QList<LspBridge::ServerSpec> specs;
    if (tyRuff) {
        specs.append({QStringLiteral("ty"), {QStringLiteral("server")}});
        specs.append({QStringLiteral("ruff"), {QStringLiteral("server")}});
    } else if (muxMode) {
        QStringList cur;
        for (int i = idx; i < args.size(); ++i) {
            if (args.at(i) == QLatin1String("--")) {
                if (!cur.isEmpty()) {
                    specs.append({cur.first(), cur.mid(1)});
                    cur.clear();
                }
            } else {
                cur.append(args.at(i));
            }
        }
        if (!cur.isEmpty()) {
            specs.append({cur.first(), cur.mid(1)});
        }
    } else {
        if (idx < args.size()) {
            specs.append({args.at(idx), args.mid(idx + 1)});
        }
    }

    if (specs.isEmpty()) {
        printUsage();
        return 2;
    }

    LspBridge::LspBridgeApp bridge(specs, quietServer);

    if (::pipe(g_sigPipe) == 0) {
        ::fcntl(g_sigPipe[0], F_SETFL, O_NONBLOCK);
        ::fcntl(g_sigPipe[1], F_SETFL, O_NONBLOCK);
        ::signal(SIGTERM, handlePosixSignal);
        ::signal(SIGINT, handlePosixSignal);
        auto *sigNotifier = new QSocketNotifier(g_sigPipe[0], QSocketNotifier::Read, &app);
        QObject::connect(sigNotifier, &QSocketNotifier::activated, &app, [&bridge]() {
            char tmp[16];
            while (::read(g_sigPipe[0], tmp, sizeof(tmp)) > 0) {
            }
            bridge.shutdownNow();
            QCoreApplication::quit();
        });
    }

    if (!bridge.start()) {
        return 1;
    }

    const int rc = app.exec();
    bridge.shutdownNow();
    if (g_sigPipe[0] >= 0) {
        ::close(g_sigPipe[0]);
    }
    if (g_sigPipe[1] >= 0) {
        ::close(g_sigPipe[1]);
    }
    return rc;
}
