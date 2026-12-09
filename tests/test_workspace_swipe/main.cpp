// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlContext>
#include <QFile>
#include <QQuickWindow>
#include <QWheelEvent>
#include <QtTest>
#include <memory>

class WorkspaceSwipeTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void init()
    {
        engine = std::make_unique<QQmlEngine>();
        QFile source(QStringLiteral(TEST_SOURCE_DIR
            "/../../src/plugins/multitaskview/qml/WorkspaceSelectionList.qml"));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray qml = source.readAll();
        // Extract the inline wheel and hover handlers with their production bindings.
        // The wheel handler closes at the same indentation as its declaration.
        const QByteArray startMarker("        WheelHandler {\n");
        const QByteArray endMarker("\n        }");
        const auto start = qml.indexOf(startMarker);
        QVERIFY2(start >= 0, "Workspace ListView WheelHandler was not found");
        const auto end = qml.indexOf(endMarker, start + startMarker.size());
        QVERIFY2(end >= 0, "Workspace ListView WheelHandler closing brace was not found");
        const auto hoverStart = qml.lastIndexOf("        HoverHandler {\n", start);
        QVERIFY2(hoverStart >= 0, "Workspace ListView HoverHandler was not found");
        const QByteArray handler = qml.mid(hoverStart, end + endMarker.size() - hoverStart);
        QVERIFY2(!handler.isEmpty(), "Workspace ListView handlers are empty");
        QVERIFY2(handler.contains("id: workspaceWheelHandler"),
                 "Extracted snippet is not the workspace wheel handler");
        QFile scene(QStringLiteral(TEST_SOURCE_DIR "/scene.qml"));
        QVERIFY(scene.open(QIODevice::ReadOnly));
        QByteArray testQml = scene.readAll();
        const QByteArray placeholder("        // WORKSPACE_WHEEL_HANDLER");
        QVERIFY(testQml.contains(placeholder));
        testQml.replace(placeholder, handler);
        engine->rootContext()->setContextProperty(
            QStringLiteral("Multitaskview"), QVariantMap{{QStringLiteral("Active"), 1}});
        QQmlComponent component(engine.get());
        component.setData(testQml, QUrl::fromLocalFile(scene.fileName()));
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        window.reset(qobject_cast<QQuickWindow *>(component.create()));
        QVERIFY(window);
        workspace = window->property("workspace").value<QObject *>();
        controller = window->property("controller").value<QObject *>();
        QVERIFY(workspace);
        QVERIFY(controller);
        QTest::qWait(20);
    }
    void cleanup()
    {
        window.reset();
        engine.reset();
    }
    void pointerLeavingCancelsBeforeRelease()
    {
        QTest::mouseMove(window.get(), QPoint(250, 150));
        wheel(-960, Qt::ScrollBegin);
        QCOMPARE(position(), 1.4);
        auto handler = window->property("handler").value<QObject *>();
        QVERIFY(handler->property("swiping").toBool());
        QTest::mouseMove(window.get(), QPoint(750, 150));
        QTRY_VERIFY(!handler->property("swiping").toBool());
        QVERIFY(!controller->property("running").toBool());
        QCOMPARE(index(), 1);
        QCOMPARE(position(), 1.0);
        QWheelEvent end(QPointF(750, 150), QPointF(750, 150), {}, {},
                        Qt::NoButton, Qt::NoModifier, Qt::ScrollEnd, false);
        QCoreApplication::sendEvent(window.get(), &end);
        QCOMPARE(index(), 1);
    }
    void reenteringDoesNotResumeCanceledGesture()
    {
        QTest::mouseMove(window.get(), QPoint(250, 150));
        wheel(-960, Qt::ScrollBegin);
        QTest::mouseMove(window.get(), QPoint(750, 150));
        QTest::mouseMove(window.get(), QPoint(250, 150));
        wheel(-960, Qt::ScrollUpdate);
        QCOMPARE(index(), 1);
        QCOMPARE(position(), 1.0);
        QVERIFY(!controller->property("running").toBool());
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 1);
        // A new gesture is still allowed after cancellation.
        wheel(-960, Qt::ScrollBegin);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 2);
    }
    void followsDistanceThenCommits()
    {
        wheel(-480, Qt::ScrollBegin);
        QCOMPARE(index(), 1);
        QCOMPARE(position(), 1.2);
        wheel(-480, Qt::ScrollUpdate);
        QCOMPARE(index(), 1);
        QCOMPARE(position(), 1.4);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 2);
        QCOMPARE(position(), 2.0);
    }
    void smallMovementReturns()
    {
        wheel(-480, Qt::ScrollBegin);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 1);
        QCOMPARE(position(), 1.0);
    }
    void boundaryBounces()
    {
        workspace->setProperty("currentIndex", 0);
        wheel(960, Qt::ScrollBegin);
        QVERIFY(controller->property("bounce").toBool());
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 0);
        QCOMPARE(position(), 0.0);
    }
    void invertedScroll()
    {
        wheel(-960, Qt::ScrollBegin, true);
        wheel(0, Qt::ScrollEnd, true);
        QCOMPARE(index(), 0);
    }
    void windowSelectionStillScrolls()
    {
        auto flickable = window->property("flickable").value<QObject *>();
        QVERIFY(flickable);
        for (const auto phase : {Qt::ScrollBegin, Qt::ScrollUpdate}) {
            QWheelEvent event(QPointF(750, 150), QPointF(750, 150), {}, QPoint(0, -120),
                              Qt::NoButton, Qt::NoModifier, phase, false);
            QCoreApplication::sendEvent(window.get(), &event);
        }
        QTRY_VERIFY(flickable->property("contentY").toReal() > 0);
        QCOMPARE(index(), 1);
        QWheelEvent end(QPointF(750, 150), QPointF(750, 150), {}, {},
                        Qt::NoButton, Qt::NoModifier, Qt::ScrollEnd, false);
        QCoreApplication::sendEvent(window.get(), &end);
    }
    void mouseWheelStaysDiscrete()
    {
        wheel(-120, Qt::NoScrollPhase);
        QCOMPARE(index(), 2);
        wheel(120, Qt::NoScrollPhase);
        QCOMPARE(index(), 1);
        QVERIFY(!controller->property("running").toBool());
    }
private:
    void wheel(int delta, Qt::ScrollPhase phase, bool inverted = false)
    {
        QWheelEvent event(QPointF(250, 150), QPointF(250, 150), {}, QPoint(0, delta),
                          Qt::NoButton, Qt::NoModifier, phase, inverted);
        QCoreApplication::sendEvent(window.get(), &event);
    }
    int index() const { return workspace->property("currentIndex").toInt(); }
    qreal position() const { return controller->property("position").toReal(); }
    std::unique_ptr<QQmlEngine> engine;
    std::unique_ptr<QQuickWindow> window;
    QObject *workspace = nullptr;
    QObject *controller = nullptr;
};
QTEST_MAIN(WorkspaceSwipeTest)
#include "main.moc"
