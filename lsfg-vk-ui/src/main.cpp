/* SPDX-License-Identifier: CC-BY-NC-ND-4.0 */

#include <QIcon>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QUrl>

#include "interface.hpp"

#include <iostream>

using namespace lsfgvk;

int main(int argc, char* argv[]) {
    std::cerr << "Running lsfg-vk-ui version " << LSFGVK_VERSION << '\n';

    const QGuiApplication app(argc, argv);
    QGuiApplication::setWindowIcon(QIcon(":/resources/gay.pancake.lsfg-vk-ui.png"));
    QGuiApplication::setApplicationName("lsfg-vk-ui");
    QGuiApplication::setApplicationDisplayName("lsfg-vk-ui");
    QQmlApplicationEngine engine;

    ui::Interface interface;
    engine.rootContext()->setContextProperty("cinterface", &interface);
    engine.load("qrc:/resources/UI.qml");

    return QGuiApplication::exec();
}
