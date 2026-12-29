#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>

#include "MainWindow.h"

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("RoverLab"));
    QApplication::setApplicationName(QStringLiteral("Rover Dashboard"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Dashboard for the ultrasound mapping rover"));
    parser.addHelpOption();
    parser.addOption({QStringLiteral("connect"), QStringLiteral("Connect to the rover at <ip> on start."), QStringLiteral("ip")});
    parser.addOption({QStringLiteral("replay"), QStringLiteral("Replay a .rvlog file on start."), QStringLiteral("file")});
    parser.addOption({QStringLiteral("grab"), QStringLiteral("Save a PNG of the window after --grab-after seconds, then quit."), QStringLiteral("png")});
    parser.addOption({QStringLiteral("grab-after"), QStringLiteral("Seconds to wait before --grab (default 5)."), QStringLiteral("s"), QStringLiteral("5")});
    parser.process(app);

    MainWindow w;
    w.resize(1500, 950);
    w.show();

    if (parser.isSet(QStringLiteral("replay")))
        w.startReplay(parser.value(QStringLiteral("replay")));
    else if (parser.isSet(QStringLiteral("connect")))
        w.connectToRover(parser.value(QStringLiteral("connect")));

    if (parser.isSet(QStringLiteral("grab"))) {
        const QString png = parser.value(QStringLiteral("grab"));
        QTimer::singleShot(int(parser.value(QStringLiteral("grab-after")).toDouble() * 1000), &w, [&w, png] {
            w.grab().save(png);
            QApplication::quit();
        });
    }

    return app.exec();
}
