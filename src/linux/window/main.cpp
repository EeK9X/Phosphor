// phosphor-window: Phosphor's settings window on Linux. The launcher (phosphor without a game) starts it, once the
// settings files are there.

#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QNetworkProxyFactory>

#include <unistd.h>

#include "window.h"

int main(int argc, char** argv) {
    QGuiApplication::setDesktopFileName("phosphor");
    QApplication app(argc, argv);
    QApplication::setApplicationName("Phosphor");
    QApplication::setStyle("Fusion");
    const QString here = QCoreApplication::applicationDirPath(), folder = QDir(here + "/..").canonicalPath();
    if (!qEnvironmentVariableIsSet("PHOSPHOR_CONFIG")) {   // opened by itself
        const QByteArray launcher = (folder + "/phosphor").toUtf8();
        execl(launcher.constData(), launcher.constData(), nullptr);
        return 1;
    }
    QNetworkProxyFactory::setUseSystemConfiguration(true);
    QApplication::setWindowIcon(QIcon(here + "/phosphor.png"));
    phosphor::linux_app::Window window(folder);
    window.show();
    return app.exec();
}
