// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "workspace/workspace.h"
#include "workspace/workspaceanimationcontroller.h"
#include "treelanduserconfig.hpp"
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlContext>
#include <QFile>
#include <QQuickWindow>
#include <QPointingDevice>
#include <QWheelEvent>
#include <QtTest>
#include <memory>

// Keep configuration reads and writes in memory; never contact the system service.
class SwipeConfigBackend : public DTK_CORE_NAMESPACE::DConfigBackend
{
public:
    bool load(const QString &) override { return true; }
    bool isValid() const override { return true; }
    QStringList keyList() const override { return values.keys(); }
    QVariant value(const QString &key, const QVariant &fallback) const override
    { return values.value(key, fallback); }
    void setValue(const QString &key, const QVariant &value) override { values.insert(key, value); }
    void reset(const QString &key) override { values.remove(key); }
    bool isDefaultValue(const QString &key) const override { return !values.contains(key); }
    bool isReadOnly(const QString &) const override { return false; }
    QString name() const override { return QStringLiteral("swipe-test"); }
private:
    QVariantMap values{{QStringLiteral("numWorkspace"), 3},
                       {QStringLiteral("currentWorkspace"), 1},
                       {QStringLiteral("multitaskviewAnimationDuration"), 10}};
};

class WorkspaceSwipeTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void init()
    {
        config.reset(TreelandUserConfig::create(new SwipeConfigBackend,
            QStringLiteral("org.deepin.dde.treeland"), QString(), nullptr));
        QTRY_VERIFY(config->isInitializeSucceeded());
        container = std::make_unique<SurfaceContainer>(static_cast<QQuickItem *>(nullptr));
        realWorkspace = std::make_unique<Workspace>(container.get(), config.get());
        // Exercise real state and animations without a running compositor or surfaces.
        realWorkspace->setEnabled(false);
        realWorkspace->setSwitcherEnabled(false);
        realWorkspace->animationController()->setRefWidth(1);
        realWorkspace->animationController()->setRefGap(0);
        engine = std::make_unique<QQmlEngine>();
        engine->rootContext()->setContextProperty(QStringLiteral("testWorkspace"), realWorkspace.get());
        QFile source(QStringLiteral(TEST_SOURCE_DIR
            "/../../src/plugins/multitaskview/qml/WorkspaceSelectionList.qml"));
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray qml = source.readAll();
        // Extract the inline input handlers with their production bindings.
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
        realWorkspace.reset();
        container.reset();
        config.reset();
    }
    void destinationPolicy_data()
    {
        QTest::addColumn<int>("from");
        QTest::addColumn<int>("current");
        QTest::addColumn<int>("count");
        QTest::addColumn<qreal>("offset");
        QTest::addColumn<int>("target");
        QTest::newRow("positive-threshold") << 1 << 1 << 3 << qreal(0.3) << 1;
        QTest::newRow("positive-commit") << 1 << 1 << 3 << qreal(0.31) << 2;
        QTest::newRow("negative-threshold") << 1 << 1 << 3 << qreal(-0.3) << 0;
        QTest::newRow("negative-short") << 1 << 1 << 3 << qreal(-0.29) << 1;
        QTest::newRow("lower-boundary") << 0 << 0 << 3 << qreal(-1) << 0;
        QTest::newRow("upper-boundary") << 2 << 2 << 3 << qreal(1) << 2;
        QTest::newRow("selection-changed") << 1 << 0 << 3 << qreal(0.8) << 0;
    }
    void destinationPolicy()
    {
        QFETCH(int, from);
        QFETCH(int, current);
        QFETCH(int, count);
        QFETCH(qreal, offset);
        QFETCH(int, target);
        QCOMPARE(realWorkspace->count(), count);
        realWorkspace->setCurrentIndex(from);
        realWorkspace->updateSwipe(offset);
        realWorkspace->setCurrentIndex(current);
        realWorkspace->finishSwipe();
        QCOMPARE(index(), target);
    }
    void workspaceRemovedDuringSwipe()
    {
        realWorkspace->setCurrentIndex(2);
        realWorkspace->updateSwipe(0.4);
        realWorkspace->removeModel(2);
        QCOMPARE(realWorkspace->count(), 2);
        realWorkspace->finishSwipe();
        QCOMPARE(index(), 1);
        QTRY_COMPARE(position(), 1.0);
    }
    void swipeDoesNotReplayQueuedBounce_data()
    {
        QTest::addColumn<bool>("scroll");
        QTest::addColumn<bool>("previousFinished");
        QTest::newRow("two-finger-interrupts-slide") << true << false;
        QTest::newRow("four-finger-interrupts-slide") << false << false;
        QTest::newRow("two-finger-after-bounce") << true << true;
        QTest::newRow("four-finger-after-bounce") << false << true;
    }
    void swipeDoesNotReplayQueuedBounce()
    {
        QFETCH(bool, scroll);
        QFETCH(bool, previousFinished);
        auto animation = realWorkspace->animationController();
        auto groups = animation->findChildren<QSequentialAnimationGroup *>();
        QSequentialAnimationGroup *bounce = nullptr;
        for (auto group : groups) {
            if (group->animationCount() == 2)
                bounce = group;
        }
        QVERIFY(bounce);
        // A boundary wheel event can queue a bounce during an existing slide.
        animation->slide(1, 2);
        animation->bounce(2, WorkspaceAnimationController::Right);
        if (previousFinished)
            QTRY_VERIFY(!animation->running());
        QSignalSpy bounceStates(bounce, &QAbstractAnimation::stateChanged);
        if (scroll) {
            wheel(-960, Qt::ScrollBegin);
            wheel(0, Qt::ScrollEnd);
        } else {
            realWorkspace->updateSwipe(0.4);
            realWorkspace->finishSwipe();
        }
        QCOMPARE(index(), 2);
        QTRY_VERIFY(!animation->running());
        QCOMPARE(bounceStates.count(), 0);
        QTRY_COMPARE(position(), 2.0);
    }
    void repeatedSwipeAndReset()
    {
        realWorkspace->updateSwipe(0.4);
        QCOMPARE(position(), 1.4);
        realWorkspace->finishSwipe();
        QCOMPARE(index(), 2);
        realWorkspace->finishSwipe();
        QCOMPARE(index(), 2);
        QTRY_VERIFY(!controller->property("running").toBool());

        realWorkspace->setCurrentIndex(1);
        // The same first offset must not be discarded by the previous gesture.
        realWorkspace->updateSwipe(0.4);
        QCOMPARE(position(), 1.4);
        QVERIFY(controller->property("running").toBool());
        realWorkspace->resetView();
        QVERIFY(!controller->property("running").toBool());
        realWorkspace->finishSwipe();
        QCOMPARE(index(), 1);
        // Reset must allow a fresh gesture and discard the old offset.
        realWorkspace->updateSwipe(-0.4);
        QCOMPARE(position(), 0.6);
        realWorkspace->finishSwipe();
        QCOMPARE(index(), 0);
    }
    void selectionChangesDuringSwipe()
    {
        realWorkspace->updateSwipe(0.4);
        realWorkspace->setCurrentIndex(0);
        realWorkspace->updateSwipe(0.5);
        // Motion is still relative to the captured starting workspace.
        QCOMPARE(position(), 1.5);
        realWorkspace->finishSwipe();
        QCOMPARE(index(), 0);
        QTRY_COMPARE(position(), 0.0);
    }
    void idleScrollHandlerDoesNotFinishWorkspaceSwipe()
    {
        // The four-finger path uses the same C++ API without a QML scroll sequence.
        realWorkspace->updateSwipe(0.4);
        auto view = window->property("multitaskview").value<QObject *>();
        QVERIFY(view);
        view->setProperty("status", 0);
        QVERIFY(controller->property("running").toBool());
        QCOMPARE(index(), 1);
        realWorkspace->finishSwipe();
        QCOMPARE(index(), 2);
    }
    void thumbnailInputStillWorks()
    {
        QTest::mouseMove(window.get(), QPoint(250, 150));
        QTRY_VERIFY(window->property("thumbnailHovered").toBool());
        QTest::mouseClick(window.get(), Qt::LeftButton, Qt::NoModifier, QPoint(250, 150));
        QCOMPARE(window->property("thumbnailTaps").toInt(), 1);
    }
    void detachedScrollDeviceFinishesPreview()
    {
        auto device = std::make_unique<QPointingDevice>(QStringLiteral("detachable touchpad"), 100,
            QInputDevice::DeviceType::TouchPad, QPointingDevice::PointerType::Generic,
            QInputDevice::Capability::Position | QInputDevice::Capability::Hover
                | QInputDevice::Capability::Scroll, 10, 3);
        sendWheel(QPoint(0, -960), Qt::ScrollBegin, QPointF(250, 150), device.get());
        QCOMPARE(position(), 1.4);
        device.reset();
        auto handler = window->property("handler").value<QObject *>();
        QTRY_VERIFY(!handler->property("swipeStarted").toBool());
        QTRY_VERIFY(!controller->property("running").toBool());
        QCOMPARE(index(), 2);
        QTRY_COMPARE(position(), 2.0);
        // Device removal must not prevent the next independent gesture.
        wheel(960, Qt::ScrollBegin);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 1);
    }
    void scrollStartedOutsideListIsIgnored()
    {
        QTest::mouseMove(window.get(), QPoint(750, 150));
        sendWheel(QPoint(0, -120), Qt::ScrollBegin, QPointF(750, 150));
        QTest::mouseMove(window.get(), QPoint(250, 150));
        wheel(-960, Qt::ScrollUpdate);
        auto handler = window->property("handler").value<QObject *>();
        QVERIFY(!handler->property("swipeStarted").toBool());
        QTRY_VERIFY(!controller->property("running").toBool());
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 1);
        wheel(-960, Qt::ScrollBegin);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 2);
    }
    void nonVerticalBeginDoesNotStartSwipe_data()
    {
        QTest::addColumn<QPoint>("beginDelta");
        QTest::newRow("horizontal-first") << QPoint(-120, 0);
        QTest::newRow("zero-delta-first") << QPoint();
    }
    void nonVerticalBeginDoesNotStartSwipe()
    {
        QFETCH(QPoint, beginDelta);
        QTest::mouseMove(window.get(), QPoint(250, 150));
        sendWheel(beginDelta, Qt::ScrollBegin, QPointF(250, 150));
        wheel(-960, Qt::ScrollUpdate);
        auto handler = window->property("handler").value<QObject *>();
        QVERIFY(!handler->property("swipeStarted").toBool());
        QTRY_VERIFY(!controller->property("running").toBool());
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 1);
        // A fresh vertical gesture can still switch workspaces.
        wheel(-960, Qt::ScrollBegin);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 2);
    }
    void pointerLeavingFinishesCurrentProgress_data()
    {
        QTest::addColumn<int>("startIndex");
        QTest::addColumn<int>("delta");
        QTest::addColumn<int>("expectedIndex");
        QTest::newRow("short-movement-returns") << 1 << -480 << 1;
        QTest::newRow("next-workspace") << 1 << -960 << 2;
        QTest::newRow("previous-workspace") << 1 << 960 << 0;
        QTest::newRow("boundary-returns") << 0 << 960 << 0;
        QTest::newRow("large-movement-stays-adjacent") << 1 << -7200 << 2;
    }
    void pointerLeavingFinishesCurrentProgress()
    {
        QFETCH(int, startIndex);
        QFETCH(int, delta);
        QFETCH(int, expectedIndex);
        workspace->setProperty("currentIndex", startIndex);
        QTest::mouseMove(window.get(), QPoint(250, 150));
        wheel(delta, Qt::ScrollBegin);
        auto handler = window->property("handler").value<QObject *>();
        QVERIFY(handler->property("swipeStarted").toBool());
        QTest::mouseMove(window.get(), QPoint(750, 150));
        QTRY_VERIFY(!handler->property("swipeStarted").toBool());
        QTRY_VERIFY(!controller->property("running").toBool());
        QCOMPARE(index(), expectedIndex);
        QTRY_COMPARE(position(), qreal(expectedIndex));
        QWheelEvent end(QPointF(750, 150), QPointF(750, 150), {}, {},
                        Qt::NoButton, Qt::NoModifier, Qt::ScrollEnd, false);
        QCoreApplication::sendEvent(window.get(), &end);
        QCOMPARE(index(), expectedIndex);
    }
    void disabledViewFinishesPreview()
    {
        QTest::mouseMove(window.get(), QPoint(250, 150));
        wheel(-960, Qt::ScrollBegin);
        QCOMPARE(position(), 1.4);
        auto view = window->property("multitaskview").value<QObject *>();
        QVERIFY(view);
        view->setProperty("status", 0);
        auto handler = window->property("handler").value<QObject *>();
        QTRY_VERIFY(!handler->property("swipeStarted").toBool());
        QTRY_VERIFY(!controller->property("running").toBool());
        QCOMPARE(index(), 2);
        QTRY_COMPARE(position(), 2.0);
    }
    void reenteringDoesNotResumeFinishedGesture()
    {
        QTest::mouseMove(window.get(), QPoint(250, 150));
        wheel(-960, Qt::ScrollBegin);
        QTest::mouseMove(window.get(), QPoint(750, 150));
        QCOMPARE(index(), 2);
        QTest::mouseMove(window.get(), QPoint(250, 150));
        wheel(-960, Qt::ScrollUpdate);
        QCOMPARE(index(), 2);
        QTRY_COMPARE(position(), 2.0);
        QTRY_VERIFY(!controller->property("running").toBool());
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 2);
        // A new independent gesture is allowed after progress-based completion.
        wheel(960, Qt::ScrollBegin);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 1);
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
        QTRY_COMPARE(position(), 2.0);
    }
    void smallMovementReturns()
    {
        wheel(-480, Qt::ScrollBegin);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 1);
        QTRY_COMPARE(position(), 1.0);
    }
    void boundaryBounces()
    {
        workspace->setProperty("currentIndex", 0);
        wheel(960, Qt::ScrollBegin);
        // Edge movement is resisted by the real animation controller.
        QVERIFY(position() < 0);
        QVERIFY(position() > -0.4);
        wheel(0, Qt::ScrollEnd);
        QCOMPARE(index(), 0);
        QTRY_COMPARE(position(), 0.0);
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
        QTRY_VERIFY(!controller->property("running").toBool());
    }
private:
    void wheel(int delta, Qt::ScrollPhase phase, bool inverted = false)
    {
        QWheelEvent event(QPointF(250, 150), QPointF(250, 150), {}, QPoint(0, delta),
                          Qt::NoButton, Qt::NoModifier, phase, inverted);
        QCoreApplication::sendEvent(window.get(), &event);
    }
    void sendWheel(const QPoint &delta, Qt::ScrollPhase phase, const QPointF &pos,
                   const QPointingDevice *device = QPointingDevice::primaryPointingDevice())
    {
        QWheelEvent event(pos, window->mapToGlobal(pos), {}, delta,
                          Qt::NoButton, Qt::NoModifier, phase, false,
                          Qt::MouseEventNotSynthesized, device);
        QCoreApplication::sendEvent(window.get(), &event);
    }
    int index() const { return workspace->property("currentIndex").toInt(); }
    qreal position() const { return controller->property("viewportPos").toReal(); }
    std::unique_ptr<TreelandUserConfig> config;
    std::unique_ptr<SurfaceContainer> container;
    std::unique_ptr<Workspace> realWorkspace;
    std::unique_ptr<QQmlEngine> engine;
    std::unique_ptr<QQuickWindow> window;
    QObject *workspace = nullptr;
    QObject *controller = nullptr;
};
QTEST_MAIN(WorkspaceSwipeTest)
#include "main.moc"
