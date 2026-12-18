// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#include "input/compositorinputfilter.h"
#include "input/inputcontext.h"
#include <private/wtoplevelsurface_p.h>
#include <wsurfaceitem.h>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QtTest>

WAYLIB_SERVER_USE_NAMESPACE

class InputContextProbe : public InputContext
{
public:
    int activations = 0;
    bool available() const override { return true; }
    bool locked() const override { return false; }
    bool normal() const override { return false; }
    bool isSelecting() const override { return false; }
    bool ownsSeat(WSeat *) const override { return false; }
    bool switchVirtualTerminal(int) override { return false; }
    bool toggleDebugView() override { return false; }
    WSeat *primarySeat() const override { return nullptr; }
    SeatSurfaceManager *seatContainer(WSeat *) const override { return nullptr; }
    SurfaceWrapper *surface(WSurface *) const override { return nullptr; }
    void activateSurface(WSurface *, WSeat *, Qt::FocusReason) override { ++activations; }
    void moveResize(WSeat *, const QPointF &) override {}
    void endMoveResize(WSeat *) override {}
    void cancelMoveResize(WSeat *) override {}
    void detectEdgeTiling(WSeat *) override {}
};

// Call the virtual hooks through their base interface without exposing the
// compositor filter's private overrides in production.
class FilterHooks : public WSeatEventFilter
{
public:
    static auto handled() { return &FilterHooks::afterHandleEvent; }
    static auto unhandled() { return &FilterHooks::unacceptedEvent; }
};

class ToplevelProbe : public WToplevelSurface
{
public:
    ToplevelProbe() : WToplevelSurface(*new WToplevelSurfacePrivate(this)) {}
    QRect getContentGeometry() const override { return {}; }
    bool checkNewSize(const QSize &, QSize *) override { return true; }
};

class InputScrollFocusTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void scrollBeginDoesNotActivate_data()
    {
        QTest::addColumn<bool>("handled");
        QTest::newRow("surface") << true;
        QTest::newRow("background") << false;
    }
    void scrollBeginDoesNotActivate()
    {
        QFETCH(bool, handled);
        InputContextProbe context;
        WSeat seat;
        CompositorInputFilter filter(&context, nullptr, nullptr, nullptr, nullptr);
        seat.setEventFilter(&filter);
        ToplevelProbe toplevel;
        WSurfaceItem item;
        item.setShellSurface(&toplevel);
        QWheelEvent event(QPointF(10, 10), QPointF(10, 10), {}, QPoint(0, -120),
                          Qt::NoButton, Qt::NoModifier, Qt::ScrollBegin, false);
        QVERIFY(event.isBeginEvent());
        if (handled)
            (filter.*FilterHooks::handled())(&seat, nullptr, &item, nullptr, &event);
        else
            (filter.*FilterHooks::unhandled())(&seat, nullptr, &event);
        seat.setEventFilter(nullptr);
        QCOMPARE(context.activations, 0);
    }
    void clicksStillActivate_data()
    {
        QTest::addColumn<bool>("handled");
        QTest::newRow("surface") << true;
        QTest::newRow("background") << false;
    }
    void clicksStillActivate()
    {
        QFETCH(bool, handled);
        InputContextProbe context;
        WSeat seat;
        CompositorInputFilter filter(&context, nullptr, nullptr, nullptr, nullptr);
        seat.setEventFilter(&filter);
        ToplevelProbe toplevel;
        WSurfaceItem item;
        item.setShellSurface(&toplevel);
        QMouseEvent event(QEvent::MouseButtonPress, QPointF(10, 10), QPointF(10, 10),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        if (handled)
            (filter.*FilterHooks::handled())(&seat, nullptr, &item, nullptr, &event);
        else
            (filter.*FilterHooks::unhandled())(&seat, nullptr, &event);
        seat.setEventFilter(nullptr);
        QCOMPARE(context.activations, 1);
    }
};
QTEST_MAIN(InputScrollFocusTest)
#include "main.moc"
