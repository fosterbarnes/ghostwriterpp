/*
 * SPDX-FileCopyrightText: 2014-2024 Megan Conkle <megan.conkle@kdemail.net>
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QGuiApplication>
#include <QDate>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QLibraryInfo>
#include <QLocalServer>
#include <QLocalSocket>
#include <QLocale>
#include <QStandardPaths>
#include <QTranslator>
#include <QWindow>

#include <KAboutData>
#include <KToolTipHelper>

#include "logging.h"
#include "mainwindow.h"
#include "settings/appsettings.h"

#ifdef Q_OS_WIN32
#include <windows.h>
#endif

// Single instance: a later launch hands its file to the running window over a
// local socket (named pipe on Windows) and exits, so an already open file
// switches to its tab instead of opening a second window. Protocol: one
// UTF-8 absolute path (or empty = just raise) terminated by '\n'.

// Per user and per app, since the app data path differs per account.
static QString instanceServerName()
{
    const QByteArray scope = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation).toUtf8();
    return QStringLiteral("ghostwriterpp-")
        + QString::fromLatin1(QCryptographicHash::hash(scope, QCryptographicHash::Sha1).toHex().left(16));
}

static bool forwardToRunningInstance(const QString &serverName, const QString &filePath)
{
    QLocalSocket socket;
    socket.connectToServer(serverName);
    if (!socket.waitForConnected(500)) {
        return false;
    }

#ifdef Q_OS_WIN32
    // We are the process Explorer just launched, so we hold foreground rights;
    // pass them on or the running window can only flash in the taskbar.
    AllowSetForegroundWindow(ASFW_ANY);
#endif

    socket.write(filePath.toUtf8() + '\n');
    if (!socket.waitForBytesWritten(2000)) {
        return false;
    }
    // The server closes after reading the line.
    socket.waitForDisconnected(2000);
    return true;
}

static void listenForForwardedPaths(QLocalServer *server, ghostwriterpp::MainWindow *window)
{
    auto accept = [server, window]() {
        while (QLocalSocket *socket = server->nextPendingConnection()) {
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            auto readPath = [socket, window]() {
                if (!socket->canReadLine()) {
                    return;
                }
                const QString path = QString::fromUtf8(socket->readLine()).trimmed();
                socket->disconnectFromServer();
                window->openExternalPath(path);
            };
            QObject::connect(socket, &QLocalSocket::readyRead, window, readPath);
            readPath();
        }
    };
    QObject::connect(server, &QLocalServer::newConnection, window, accept);
    // Launches that connected while the window was being built.
    accept();
}

int main(int argc, char *argv[])
{
    // Set up customized logging.
    qSetMessagePattern(
        "[%{time process} %{pid} %{appname} %{if-category} %{category}%{endif}] "
        "%{if-debug}DEBUG   %{endif}"
        "%{if-info}INFO    %{endif}"
        "%{if-warning}WARNING %{endif}"
        "%{if-critical}CRITICAL%{endif}"
        "%{if-fatal}FATAL   %{endif}"
        "%{if-debug}  %{function}():%{endif}"
        "  %{message}"
        "%{if-debug} (%{file}:%{line})%{endif}");
    qInstallMessageHandler(ghostwriterpp::logMessage);

    bool disableGPU = false;

    // Unfortunately, we must preparse the arguments for the --disable-gpu
    // option rather than using QCommandLineParser since we must set the
    // software rendering attribute before creating the QApplication.
    //
    for (int i = 0; i < argc; i++) {
        if (0 == strcmp(argv[i], "--disable-gpu")) {
            disableGPU = true;
            break;
        }
    }

    if (disableGPU) {
        QCoreApplication::setAttribute(Qt::AA_UseSoftwareOpenGL);
    }

    // --disable-gpu selects software OpenGL before QApplication is created
    // (see preparse loop above). Qt 6 no longer offers ANGLE / AA_UseOpenGLES.

    QCoreApplication::setAttribute(Qt::AA_CompressHighFrequencyEvents);
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

    QApplication app(argc, argv);
    QGuiApplication::setQuitOnLastWindowClosed(false);

    qApp->installEventFilter(KToolTipHelper::instance());

#if defined(Q_OS_LINUX)
    QGuiApplication::setDesktopFileName(QStringLiteral("org.kde.ghostwriterpp"));
#endif

    KAboutData aboutData(QStringLiteral("ghostwriterpp"),
                    QCoreApplication::translate("main", "ghostwriter++"),
                    APPVERSION);

    aboutData.setOrganizationDomain("kde.org");
    aboutData.setShortDescription(QCoreApplication::translate("main",
        "A markdown editor"));

    aboutData.setOtherText("<img src=\":/resources/banner.png\">");
    aboutData.addAuthor("Megan Conkle", "Developer",
        "megan.conkle@kdemail.net");
    aboutData.addCredit("Graeme Gott",
        QCoreApplication::translate("main",
            "FocusWriter developer, whose Qt code mentored me"),
        "graeme@gottcode.org",
        "gottcode.org");
    aboutData.addCredit("Dmitry Shachnev",
        QCoreApplication::translate("main",
            "ReText developer, whose algorithms helped immensely"),
        QString(),
        "https://github.com/retext-project/retext");
    aboutData.addCredit("Gabriel M. Beddingfield",
        QCoreApplication::translate("main",
            "StretchPlayer developer, whose application showed me how to make frameless windows in Qt"),
        QString(),
        "https://www.teuton.org/~gabriel/stretchplayer/");
    aboutData.addCredit("Wolf Vollprecht",
        QCoreApplication::translate("main",
            "UberWriter (now Apostrophe) developer, for providing inspiration"),
        QString(),
        "https://www.wolfvollprecht.de");
    aboutData.addCredit(QCoreApplication::translate("main", "Other Contributors"),
        QCoreApplication::translate("main",
            "Everyone who provided translations, documentation, bug fixes, or new features over the years"),
        QString(),
        QString());
    aboutData.addComponent("cmark-gfm", 
        QCoreApplication::translate("main",
            "An extended version of the C reference implementation of CommonMark"),
        QString(),
        "https://github.com/github/cmark-gfm");
    aboutData.addComponent("React", QCoreApplication::translate("main", "A JavaScript library for building user interfaces"), QString(), "https://reactjs.org");
    aboutData.addComponent("MathJax", 
        QCoreApplication::translate("main",
            "A JavaScript display engine for mathematics"),
        QString(),
        "https://www.mathjax.org/");
    aboutData.setLicense(KAboutLicense::GPL_V3);
    aboutData.setCopyrightStatement(QCoreApplication::translate("main",
        "Copyright 2014-%1 The ghostwriter++ team")
            .arg(QDateTime::currentDateTime().date().year()));
    aboutData.setHomepage("https://ghostwriter.kde.org");
    aboutData.setDesktopFileName(QStringLiteral("org.kde.ghostwriterpp"));

    // Set the application metadata.
    KAboutData::setApplicationData(aboutData);

    // Internal name must stay CSS-safe for Qt style sheet selectors (see .res/ui/widgets.qss).
    QCoreApplication::setApplicationName(QStringLiteral("ghostwriterpp"));
    QGuiApplication::setApplicationDisplayName(
        QCoreApplication::translate("main", "ghostwriter++"));

    // Call this to force settings initialization before the application
    // fully launches.
    //
    ghostwriterpp::AppSettings::instance();

    QString filePath = QString();

    QCommandLineParser clParser;
    aboutData.setupCommandLine(&clParser);
    clParser.setApplicationDescription(QCoreApplication::translate("main",
        "Welcome to ghostwriter++!"));
    clParser.addPositionalArgument("file",
        QCoreApplication::translate("main", "(Optional) File to open."));

    QCommandLineOption renderingOption("disable-gpu",
        QCoreApplication::translate("main", "Disables GPU acceleration."));

    QCommandLineOption debugLogOption(QStringLiteral("debug-log"),
        QCoreApplication::translate("main",
            "Append all Qt log output to a file in the system temp directory (ghostwriter++_last_run.log)."));
    QCommandLineOption logFileOption(QStringLiteral("log-file"),
        QCoreApplication::translate("main", "Append all Qt log output to the given file."),
        QCoreApplication::translate("main", "path"));

    clParser.addOption(renderingOption);
    clParser.addOption(debugLogOption);
    clParser.addOption(logFileOption);
    clParser.process(app);
    aboutData.processCommandLine(&clParser);

    {
        const QString envPath = qEnvironmentVariable("GHOSTWRITER_LOG_FILE");
        if (!envPath.isEmpty()) {
            ghostwriterpp::setLogMirrorFilePath(envPath);
        }
        if (clParser.isSet(logFileOption)) {
            ghostwriterpp::setLogMirrorFilePath(clParser.value(logFileOption));
        } else if (clParser.isSet(debugLogOption)) {
            ghostwriterpp::setLogMirrorFilePath(
                QDir::temp().absoluteFilePath(QStringLiteral("ghostwriter++_last_run.log")));
        }
    }

    QStringList posArgs = clParser.positionalArguments();

    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("ghostwriter")));

    if (posArgs.size() > 0) {
        filePath = posArgs.first();
    }

    const QString serverName = instanceServerName();
    const QString forwardPath = filePath.isEmpty() ? QString() : QFileInfo(filePath).absoluteFilePath();
    if (forwardToRunningInstance(serverName, forwardPath)) {
        return 0;
    }

    // Listen before building the window so launches during startup queue up.
    // A stale socket file left by a crash (Unix) blocks listen(); remove it.
    QLocalServer server;
    QLocalServer::removeServer(serverName);
    if (!server.listen(serverName)) {
        qWarning() << "Single-instance server failed:" << server.errorString();
    }

    // Note: --disable-gpu option was already processed. We added it here
    //       only so it is displayed in the help output.
    ghostwriterpp::MainWindow window(filePath);

    if (server.isListening()) {
        listenForForwardedPaths(&server, &window);
    }

    return app.exec();
}
