// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wsgbatchrenderer_p.h"
#include "wsgcontext_p.h"
#include "wsgdamagelog_p.h"
#include "wsgdamagetracker_p.h"
#include "wsgviewport_p.h"

#include <private/qquickitem_p.h>
#include <private/qquickwindow_p.h>
#include <rhi/qrhi.h>

#include <QCoreApplication>
#include <QMetaMethod>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSGSimpleRectNode>
#include <QScopeGuard>
#include <QTest>
#include <QVariant>
#include <QVulkanInstance>

#include <memory>

#ifdef TEST_HAS_X11
#include <X11/Xlib.h>
#endif

WAYLIB_SERVER_USE_NAMESPACE

namespace {

constexpr int kSceneWidth = 800;
constexpr int kSceneHeight = 480;
constexpr int kBoundSlack = 16;

static WPixmanRegion redrawRegionForBackdropSamples(const WPixmanRegion &redraw,
                                                    const QList<QRect> &samples)
{
    if (redraw.isEmpty() || samples.isEmpty())
        return redraw;

    WPixmanRegion grown = redraw;
    bool added = true;
    while (added) {
        added = false;
        for (const QRect &sample : samples) {
            if (!grown.intersects(sample.adjusted(-1, -1, 1, 1)))
                continue;
            if ((WPixmanRegion(sample) - grown).isEmpty())
                continue;
            grown += sample;
            added = true;
        }
    }
    return grown;
}

static void applySceneDamage(WSGBatchRenderer::Renderer *batch,
                             const QRect &targetSceneRect,
                             const WPixmanRegion &extraGpu = {})
{
    WPixmanRegion scene;
    auto *tracker = batch->damageTracker();
    if (tracker) {
        auto viewport = std::make_shared<WSGViewport>();
        tracker->addViewport(viewport);
        tracker->commit();
        scene = redrawRegionForBackdropSamples(viewport->damageRegion().region,
                                              tracker->visibleBackdropSamples());
        viewport->finishFrame();
        tracker->removeViewport(viewport.get());
        if (!targetSceneRect.isEmpty())
            scene &= targetSceneRect;
    }
    WPixmanRegion gpu = scene;
    gpu += extraGpu;
    const auto coversOutput = [&](const WPixmanRegion &r) {
        return !targetSceneRect.isEmpty() && (WPixmanRegion(targetSceneRect) - r).isEmpty();
    };
    const WDamageRegion flushDamage =
        coversOutput(scene) ? WDamageRegion(true) : WDamageRegion(scene, false);
    const WDamageRegion renderDamage =
        coversOutput(gpu) ? WDamageRegion(true) : WDamageRegion(gpu, false);
    batch->setDamage(flushDamage, renderDamage, targetSceneRect);
}

const char *kSceneQml = R"QML(
import QtQuick
import QtQuick.Effects
import Waylib.Server

Item {
    id: root
    width: 800
    height: 480
    clip: true

    property alias wallpaper: wallpaper
    property alias sentinel: sentinel
    property alias target: target
    property alias field: field
    property alias cursor: cursor
    property alias btnA: btnA
    property alias btnB: btnB
    property alias menuBlur: menuBlur
    property alias menuHighlight: menuHighlight
    property alias menuProbe: menuProbe
    property var spawned: null

    Rectangle {
        id: wallpaper
        objectName: "wallpaper"
        anchors.fill: parent
        color: "#202020"
    }

    Text {
        objectName: "clock"
        x: 80; y: 320
        font.pixelSize: 48
        renderType: Text.QtRendering
    }
    Rectangle {
        id: sentinel
        objectName: "sentinel"
        x: 700; y: 20; width: 80; height: 40
        color: "#3366aa"
    }

    Rectangle {
        id: target
        objectName: "target"
        x: 80; y: 80; width: 48; height: 48
        color: "#cc3333"
        transformOrigin: Item.Center
    }

    Rectangle {
        id: field
        objectName: "field"
        x: 200; y: 200; width: 220; height: 30
        color: "#404040"
        Rectangle {
            id: cursor
            objectName: "cursor"
            x: 8; y: 6; width: 1; height: 18
            color: "white"
        }
    }

    Rectangle {
        id: btnA
        objectName: "btnA"
        x: 640; y: 420; width: 36; height: 36
        color: "#555555"
        radius: 8
    }
    Rectangle {
        id: btnB
        objectName: "btnB"
        x: 684; y: 420; width: 36; height: 36
        color: "#555555"
        radius: 8
    }

    function spawnItem() {
        spawned = Qt.createQmlObject(
            'import QtQuick; Rectangle { objectName: "spawned"; x: 400; y: 60; width: 40; height: 40; color: "#33cc66" }',
            root)
        return spawned
    }

    function despawnItem() {
        if (spawned) {
            spawned.destroy()
            spawned = null
        }
    }

    function translateTarget(dx, dy) {
        var t = Qt.createQmlObject(
            'import QtQuick; Translate { x: ' + dx + '; y: ' + dy + ' }',
            target)
        target.transform = [t]
    }

    function resetScene() {
        wallpaper.visible = true
        target.opacity = 1
        target.x = 80
        target.y = 80
        target.rotation = 0
        target.scale = 1
        target.color = "#cc3333"
        if (target.transform.length)
            target.transform = []
        cursor.opacity = 1
        despawnItem()
    }

    // A scene item behind the blur, inside its sampling margin: repainting it
    // changes the pixels the blit reads, so the whole blur has to be redone.
    Rectangle {
        id: menuBehind
        objectName: "menuBehind"
        x: 540; y: 300; width: 24; height: 24
        color: "#22aa55"
    }

    // A blur-backed popup, like the window menu: the children below render
    // into the blitter's offscreen content, so changing them never reaches the
    // scene graph walk. The blitter still has to repaint its whole quad (and
    // its sampling margin) or the previous content shows through.
    RenderBufferBlitter {
        id: menuBlur
        objectName: "menuBlur"
        x: 480; y: 260; width: 200; height: 160
        readonly property int blurMax: 24
        damageExpansion: blurMax

        Item {
            anchors.fill: parent
            MultiEffect {
                anchors.fill: parent
                source: menuBlur.content
                autoPaddingEnabled: false
                blurEnabled: true
                blur: 1.0
                blurMax: menuBlur.blurMax
            }
        }

        Rectangle {
            id: menuHighlight
            objectName: "menuHighlight"
            anchors.fill: parent
            color: "#3366cc"
        }
    }

    // A small scene item on top of the blur, like a hardware cursor: touching
    // it must promote the whole blur region to damage.
    Rectangle {
        id: menuProbe
        objectName: "menuProbe"
        x: 560; y: 320; width: 12; height: 12
        color: "#cc3333"
    }
}
)QML";

struct Snapshot
{
    bool valid = false;
    bool full = false;
    WPixmanRegion region;

    QString dump() const
    {
        if (!valid)
            return QStringLiteral("invalid-renderer");
        return WSGDamageLog::describe(region, full);
    }

    int area() const
    {
        int total = 0;
        int count = 0;
        const pixman_box32_t *boxes = region.rectangles(&count);
        for (int i = 0; i < count && boxes; ++i)
            total += (boxes[i].x2 - boxes[i].x1) * (boxes[i].y2 - boxes[i].y1);
        return total;
    }
};

QRect sceneRect(QQuickItem *item)
{
    if (!item)
        return { };
    return item->mapRectToScene(item->boundingRect()).toAlignedRect();
}

QRect inflatedUnion(const QRect &a, const QRect &b, int slack)
{
    return a.united(b).adjusted(-slack, -slack, slack, slack);
}

} // namespace

class WSGDamageSceneTest : public QObject
{
    Q_OBJECT

private:
    QQuickItem *named(const char *name) const
    {
        return m_root ? m_root->findChild<QQuickItem*>(QLatin1String(name)) : nullptr;
    }

    WSGBatchRenderer::Renderer *renderer() const
    {
        if (!m_window)
            return nullptr;
        return dynamic_cast<WSGBatchRenderer::Renderer*>(
            QQuickWindowPrivate::get(m_window.get())->renderer);
    }

    Snapshot take(bool draw = false)
    {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        m_rc->polishItems();
        m_rc->beginFrame();
        m_rc->sync();

        Snapshot snap;
        auto *batch = renderer();
        if (batch) {
            batch->preprocessForDamage();
            if (batch->deviceRect().isEmpty())
                batch->setDeviceRect(QRect(0, 0, kSceneWidth, kSceneHeight));
            applySceneDamage(batch, QRect(0, 0, kSceneWidth, kSceneHeight));
            snap.valid = true;
            snap.full = batch->lastRenderRegion().isFull;
            snap.region = batch->lastRenderRegion().region;
            if (draw) {
                batch->setDamageScissorTarget(m_rt.get());
                m_rc->render();
                batch->setDamageScissorTarget(nullptr);
            }
        }
        m_rc->endFrame();
        return snap;
    }

    void expectValid(const Snapshot &snap, const char *what)
    {
        QVERIFY2(snap.valid,
                 qPrintable(QStringLiteral("%1: %2").arg(QLatin1String(what), snap.dump())));
    }

    void expectNotFull(const Snapshot &snap, const char *what)
    {
        expectValid(snap, what);
        QVERIFY2(!snap.full,
                 qPrintable(QStringLiteral("%1: expected partial damage, got %2")
                                .arg(QLatin1String(what), snap.dump())));
    }

    void expectCovers(const Snapshot &snap, const QRect &rect, const char *what)
    {
        expectNotFull(snap, what);
        if (rect.isEmpty())
            return;
        QRect probe = rect.adjusted(1, 1, -1, -1);
        if (probe.isEmpty())
            probe = rect;
        QVERIFY2((WPixmanRegion(probe) - snap.region).isEmpty(),
                 qPrintable(QStringLiteral("%1: damage %2 missed %3,%4 %5x%6")
                                .arg(QLatin1String(what), snap.dump())
                                .arg(rect.x())
                                .arg(rect.y())
                                .arg(rect.width())
                                .arg(rect.height())));
    }

    void expectAvoids(const Snapshot &snap, const QRect &rect, const char *what)
    {
        expectNotFull(snap, what);
        QVERIFY2(!snap.region.intersects(rect),
                 qPrintable(QStringLiteral("%1: damage %2 leaked into %3,%4 %5x%6")
                                .arg(QLatin1String(what), snap.dump())
                                .arg(rect.x())
                                .arg(rect.y())
                                .arg(rect.width())
                                .arg(rect.height())));
    }

    void expectBoundedBy(const Snapshot &snap, const QRect &box, const char *what)
    {
        expectNotFull(snap, what);
        const QRect allowed = box.adjusted(-kBoundSlack, -kBoundSlack, kBoundSlack, kBoundSlack);
        const QRect bound = snap.region.boundingRect();
        QVERIFY2(
            allowed.contains(bound),
            qPrintable(QStringLiteral("%1: bounding %2,%3 %4x%5 outside %6,%7 %8x%9 (damage %10)")
                           .arg(QLatin1String(what))
                           .arg(bound.x())
                           .arg(bound.y())
                           .arg(bound.width())
                           .arg(bound.height())
                           .arg(allowed.x())
                           .arg(allowed.y())
                           .arg(allowed.width())
                           .arg(allowed.height())
                           .arg(snap.dump())));
    }

    std::unique_ptr<QQuickRenderControl> m_rc;
    std::unique_ptr<QVulkanInstance> m_vulkan;
    std::unique_ptr<QQuickWindow> m_window;
    std::unique_ptr<QQmlEngine> m_engine;
    std::unique_ptr<QRhiTexture> m_tex;
    std::unique_ptr<QRhiRenderBuffer> m_ds;
    std::unique_ptr<QRhiTextureRenderTarget> m_rt;
    std::unique_ptr<QRhiRenderPassDescriptor> m_rp;
    QQuickItem *m_root = nullptr;

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void init();

    void moveItem_unionsOldAndNew();
    void addItem_damagesOnlyNewBounds();
    void removeItem_damagesOnlyOldBounds();
    void rotateItem_unionsOldAndNew();
    void scaleItem_unionsOldAndNew();
    void transformItem_unionsOldAndNew();
    void caretBlink_doesNotCoverButtons();
    void clockText_damagesBeforeRender();
    void deferredGeometry_preprocessesOncePerInspection();
    void idle_isEmptyOrTiny();
    void trackingDisabled_reportsFull();
    void viewportBufferDamage_onIdleTree();
    void rectangleColorChange_damagesOnlyTarget();
    void blitterDamage_repaintsWholeBlurRegion();
    void globalDamageSwitch_restoresFullRedraw();
};

void WSGDamageSceneTest::initTestCase()
{
    WSGContext::ensureInstalled();

    // The vulkan child needs an explicit instance attached before the render
    // control initializes; skip only when creation itself fails.
    if (qgetenv("QSG_RHI_BACKEND") == "vulkan") {
        m_vulkan = std::make_unique<QVulkanInstance>();
        if (!m_vulkan->create())
            QSKIP("QVulkanInstance::create() failed, skipping the Vulkan child");
    }

    m_rc = std::make_unique<QQuickRenderControl>();
    m_window = std::make_unique<QQuickWindow>(m_rc.get());
    m_window->setColor(QColor(32, 32, 32));
    if (m_vulkan)
        m_window->setVulkanInstance(m_vulkan.get());
    m_window->resize(kSceneWidth, kSceneHeight);
    m_window->contentItem()->setSize(QSizeF(kSceneWidth, kSceneHeight));

#ifdef TEST_HAS_X11
    // Broken GLX (BadValue on GLXCreateNewContext) aborts via the default
    // X handler instead of failing QRhi. Ignore so initialize() can QSKIP.
    if (qgetenv("QSG_RHI_BACKEND") == "opengl")
        XSetErrorHandler([](Display *, XErrorEvent *) { return 0; });
#endif

    if (!m_rc->initialize()) {
        qWarning("QQuickRenderControl::initialize() failed (api=%d)",
                 int(m_window->rendererInterface() ? m_window->rendererInterface()->graphicsApi()
                                                   : QSGRendererInterface::Unknown));
        QSKIP("QQuickRenderControl::initialize() failed");
    }

    QRhi *rhi = m_rc->rhi();
    if (!rhi)
        QSKIP("QQuickRenderControl has no QRhi");

    const QSize pixelSize(kSceneWidth, kSceneHeight);
    m_tex.reset(rhi->newTexture(QRhiTexture::RGBA8, pixelSize, 1, QRhiTexture::RenderTarget));
    if (!m_tex || !m_tex->create())
        QSKIP("Could not create offscreen color texture");
    m_ds.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, pixelSize, 1));
    if (!m_ds || !m_ds->create())
        QSKIP("Could not create offscreen depth buffer");
    QRhiTextureRenderTargetDescription rtDesc(QRhiColorAttachment(m_tex.get()));
    rtDesc.setDepthStencilBuffer(m_ds.get());
    m_rt.reset(rhi->newTextureRenderTarget(rtDesc));
    if (!m_rt)
        QSKIP("Could not create offscreen render target");
    m_rp.reset(m_rt->newCompatibleRenderPassDescriptor());
    m_rt->setRenderPassDescriptor(m_rp.get());
    if (!m_rt->create())
        QSKIP("Could not create offscreen render pass");
    m_window->setRenderTarget(QQuickRenderTarget::fromRhiRenderTarget(m_rt.get()));

    m_engine = std::make_unique<QQmlEngine>();
    QQmlComponent component(m_engine.get());
    component.setData(QByteArray(kSceneQml), QUrl(QStringLiteral("qrc:/wsgdamage/scene.qml")));
    QObject *obj = component.create();
    if (!obj) {
        const QString errors = component.errorString();
        QFAIL(qPrintable(QStringLiteral("failed to create scene QML: %1").arg(errors)));
    }
    m_root = qobject_cast<QQuickItem*>(obj);
    QVERIFY(m_root);
    m_root->setParentItem(m_window->contentItem());
    m_root->setSize(QSizeF(kSceneWidth, kSceneHeight));

    for (int i = 0; i < 3; ++i)
        take();

    if (!renderer())
        QSKIP("WSGBatchRenderer was not installed for this scene graph");
}

void WSGDamageSceneTest::cleanupTestCase()
{
    if (m_root) {
        m_root->setParentItem(nullptr);
        delete m_root;
        m_root = nullptr;
    }
    if (m_window)
        m_window->setRenderTarget(QQuickRenderTarget());
    m_rt.reset();
    m_rp.reset();
    m_ds.reset();
    m_tex.reset();
    m_engine.reset();
    m_window.reset();
    m_rc.reset();
}

void WSGDamageSceneTest::init()
{
    QVERIFY(m_root);
    QVERIFY(QMetaObject::invokeMethod(m_root, "resetScene", Qt::DirectConnection));
    take();
}

void WSGDamageSceneTest::addItem_damagesOnlyNewBounds()
{
    QVERIFY(QMetaObject::invokeMethod(m_root, "spawnItem", Qt::DirectConnection));
    auto *spawned = named("spawned");
    QVERIFY(spawned);
    const QRect now = sceneRect(spawned);
    const Snapshot snap = take();

    expectCovers(snap, now, "add");
    expectAvoids(snap, sceneRect(named("sentinel")), "add sentinel");
    expectAvoids(snap, sceneRect(named("btnA")), "add button");
    expectBoundedBy(snap, now, "add");
}

void WSGDamageSceneTest::removeItem_damagesOnlyOldBounds()
{
    QVERIFY(QMetaObject::invokeMethod(m_root, "spawnItem", Qt::DirectConnection));
    auto *spawned = named("spawned");
    QVERIFY(spawned);
    const QRect oldRect = sceneRect(spawned);
    take();

    QVERIFY(QMetaObject::invokeMethod(m_root, "despawnItem", Qt::DirectConnection));
    const Snapshot snap = take();

    expectCovers(snap, oldRect, "remove");
    expectAvoids(snap, sceneRect(named("sentinel")), "remove sentinel");
    expectAvoids(snap, sceneRect(named("btnA")), "remove button");
    expectBoundedBy(snap, oldRect, "remove");
}

void WSGDamageSceneTest::moveItem_unionsOldAndNew()
{
    auto *target = named("target");
    QVERIFY(target);
    const QRect oldRect = sceneRect(target);
    target->setX(target->x() + 80);
    target->setY(target->y() + 40);
    const QRect now = sceneRect(target);
    const Snapshot snap = take();

    expectCovers(snap, oldRect, "move old");
    expectCovers(snap, now, "move new");
    expectAvoids(snap, sceneRect(named("sentinel")), "move sentinel");
    expectBoundedBy(snap, inflatedUnion(oldRect, now, 0), "move");
}

void WSGDamageSceneTest::rotateItem_unionsOldAndNew()
{
    auto *target = named("target");
    QVERIFY(target);
    const QRect oldRect = sceneRect(target);
    target->setRotation(45);
    const QRect now = sceneRect(target);
    const Snapshot snap = take();

    expectCovers(snap, oldRect, "rotate old");
    expectCovers(snap, now, "rotate new");
    expectAvoids(snap, sceneRect(named("sentinel")), "rotate sentinel");
    expectAvoids(snap, sceneRect(named("btnA")), "rotate button");
    expectBoundedBy(snap, inflatedUnion(oldRect, now, 0), "rotate");
}

void WSGDamageSceneTest::scaleItem_unionsOldAndNew()
{
    auto *target = named("target");
    QVERIFY(target);
    const QRect oldRect = sceneRect(target);
    target->setScale(2);
    const QRect now = sceneRect(target);
    const Snapshot snap = take();

    expectCovers(snap, oldRect, "scale old");
    expectCovers(snap, now, "scale new");
    expectAvoids(snap, sceneRect(named("sentinel")), "scale sentinel");
    expectAvoids(snap, sceneRect(named("btnA")), "scale button");
    expectBoundedBy(snap, inflatedUnion(oldRect, now, 0), "scale");
}

void WSGDamageSceneTest::transformItem_unionsOldAndNew()
{
    auto *target = named("target");
    QVERIFY(target);
    const QRect oldRect = sceneRect(target);
    QVERIFY(QMetaObject::invokeMethod(m_root,
                                      "translateTarget",
                                      Qt::DirectConnection,
                                      Q_ARG(QVariant, 40),
                                      Q_ARG(QVariant, 30)));
    const QRect now = sceneRect(target);
    const Snapshot snap = take();

    expectCovers(snap, oldRect, "transform old");
    expectCovers(snap, now, "transform new");
    expectAvoids(snap, sceneRect(named("sentinel")), "transform sentinel");
    expectAvoids(snap, sceneRect(named("btnA")), "transform button");
    expectBoundedBy(snap, inflatedUnion(oldRect, now, 0), "transform");
}

void WSGDamageSceneTest::caretBlink_doesNotCoverButtons()
{
    auto *cursor = named("cursor");
    QVERIFY(cursor);
    cursor->setOpacity(cursor->opacity() > 0.5 ? 0.0 : 1.0);
    const Snapshot snap = take();

    expectNotFull(snap, "caret");
    expectCovers(snap, sceneRect(cursor), "caret");
    expectAvoids(snap, sceneRect(named("btnA")), "caret button A");
    expectAvoids(snap, sceneRect(named("btnB")), "caret button B");
    expectAvoids(snap, sceneRect(named("sentinel")), "caret sentinel");
    QVERIFY2(
        snap.area() <= 220 * 30 * 2,
        qPrintable(
            QStringLiteral("caret: area %1 too large (%2)").arg(snap.area()).arg(snap.dump())));
}

void WSGDamageSceneTest::deferredGeometry_preprocessesOncePerInspection()
{
    // The fixture's blitter requires a WOutputRenderWindow for an actual draw.
    auto *blitter = named("menuBlur");
    QVERIFY(blitter);
    blitter->setVisible(false);
    const auto restore = qScopeGuard([&] { blitter->setVisible(true); });
    take();

    struct DeferredRect : QSGSimpleRectNode {
        QRect next;
        int calls = 0;
        void preprocess() override
        {
            ++calls;
            if (rect() != next)
                setRect(next);
        }
    } node;
    node.setFlag(QSGNode::UsePreprocess);
    node.setFlag(QSGNode::OwnedByParent, false);
    node.setColor(Qt::red);
    auto *root = renderer()->rootNode();
    root->appendChildNode(&node);
    const auto remove = qScopeGuard([&] { root->removeChildNode(&node); });

    node.next = QRect(50, 350, 30, 30);
    expectCovers(take(), node.next, "deferred addition");
    QCOMPARE(node.calls, 1);
    const auto idle = take();
    expectNotFull(idle, "unchanged geometry");
    QVERIFY(idle.region.isEmpty());
    QCOMPARE(node.calls, 2);

    const QRect old = node.next;
    node.next.translate(100, 0);
    const auto moved = take(true);
    expectCovers(moved, old, "deferred old bounds");
    expectCovers(moved, node.next, "deferred new bounds");
    QCOMPARE(node.calls, 3);
}

void WSGDamageSceneTest::clockText_damagesBeforeRender()
{
    auto *clock = named("clock");
    QVERIFY(clock);
    const auto reset = qScopeGuard([&] { clock->setProperty("text", QString()); });

    // No intervening render or pointer activity to prepare the glyphs.
    for (const auto &text : { QStringLiteral("19:14"), QStringLiteral("19:15"),
                              QStringLiteral("19:16"), QString() }) {
        QVERIFY(clock->setProperty("text", text));
        const auto snap = take();
        expectNotFull(snap, "clock tick");
        QVERIFY2(snap.region.intersects(QRect(80, 320, 160, 64)), qPrintable(snap.dump()));
        const auto idle = take();
        expectNotFull(idle, "idle after clock tick");
        QVERIFY2(idle.region.isEmpty(), qPrintable(idle.dump()));
    }
}

void WSGDamageSceneTest::idle_isEmptyOrTiny()
{
    const Snapshot snap = take();
    expectValid(snap, "idle");
    QVERIFY2(!snap.full, qPrintable(QStringLiteral("idle: full damage %1").arg(snap.dump())));
    QVERIFY2(snap.area() <= 64,
             qPrintable(QStringLiteral("idle: unexpected damage %1 area=%2")
                            .arg(snap.dump())
                            .arg(snap.area())));
}

void WSGDamageSceneTest::globalDamageSwitch_restoresFullRedraw()
{
    if (!qEnvironmentVariableIsEmpty("WAYLIB_DAMAGE"))
        QSKIP("WAYLIB_DAMAGE overrides the global switch");

    auto *batch = renderer();
    QVERIFY(batch);
    const auto original = batch->damageMode();
    const QScopeGuard restore([batch, original] {
        WSGBatchRenderer::Renderer::setDamageTrackingEnabled(true);
        batch->setDamageMode(original);
    });

    // treeland's DConfig "damageTracking" drives this static.
    WSGBatchRenderer::Renderer::setDamageTrackingEnabled(false);
    QCOMPARE(WSGBatchRenderer::Renderer::defaultDamageMode(),
             WSGBatchRenderer::Renderer::DamageMode::Off);

    // Output renderers follow it on the next settle.
    batch->setDamageMode(WSGBatchRenderer::Renderer::defaultDamageMode());
    QVERIFY(!batch->damageTracker());

    auto *target = named("target");
    QVERIFY(target);
    target->setX(target->x() + 12);
    const Snapshot snap = take();
    expectValid(snap, "global switch off");
    QVERIFY2(snap.full,
             qPrintable(QStringLiteral("global switch off: expected full damage, got %1").arg(snap.dump())));

    WSGBatchRenderer::Renderer::setDamageTrackingEnabled(true);
    QCOMPARE(WSGBatchRenderer::Renderer::defaultDamageMode(),
             WSGBatchRenderer::Renderer::DamageMode::Full);
    batch->setDamageMode(WSGBatchRenderer::Renderer::defaultDamageMode());
    QVERIFY(batch->damageTracker());
}

void WSGDamageSceneTest::trackingDisabled_reportsFull()
{
    auto *batch = renderer();
    QVERIFY(batch);
    const auto was = batch->damageMode();
    batch->setDamageMode(WSGBatchRenderer::Renderer::DamageMode::Off);
    const QScopeGuard restore([batch, was] {
        batch->setDamageMode(was);
    });

    QVERIFY(!batch->damageTracker());
    auto *target = named("target");
    QVERIFY(target);
    target->setX(target->x() + 12);
    const Snapshot snap = take();
    expectValid(snap, "tracking off");
    QVERIFY2(
        snap.full,
        qPrintable(QStringLiteral("tracking off: expected full damage, got %1").arg(snap.dump())));

    batch->setDamageMode(was);
    QVERIFY(batch->damageTracker());
    const Snapshot resumed = take();
    expectValid(resumed, "tracking resumed");
    QVERIFY2(resumed.full,
             qPrintable(QStringLiteral("tracking resumed: expected full damage, got %1")
                            .arg(resumed.dump())));
}

void WSGDamageSceneTest::viewportBufferDamage_onIdleTree()
{
    const Snapshot idle = take();
    expectValid(idle, "viewport damage settle");
    QVERIFY2(!idle.full, qPrintable(QStringLiteral("settle was full: %1").arg(idle.dump())));

    auto *batch = renderer();
    QVERIFY(batch);
    const QRect bufferRect(50, 50, 40, 40);
    applySceneDamage(batch, QRect(0, 0, kSceneWidth, kSceneHeight), WPixmanRegion(bufferRect));

    Snapshot snap;
    snap.valid = true;
    snap.full = batch->lastRenderRegion().isFull;
    snap.region = batch->lastRenderRegion().region;
    expectCovers(snap, bufferRect, "viewport buffer damage");
    QVERIFY2(!batch->lastFlushRegion().isFull,
             "swapchain buffer damage must not mark the ring full");
    QVERIFY2(batch->lastFlushRegion().region.isEmpty(),
             qPrintable(QStringLiteral("flush leaked buffer damage: %1")
                            .arg(WSGDamageLog::describe(batch->lastFlushRegion().region, false))));
}

void WSGDamageSceneTest::rectangleColorChange_damagesOnlyTarget()
{
    auto *target = named("target");
    QVERIFY(target);
    target->setProperty("color", QColor("#22aa66"));
    const Snapshot snap = take();

    expectCovers(snap, sceneRect(target), "color change");
    expectAvoids(snap, sceneRect(named("sentinel")), "color sentinel");
    expectAvoids(snap, sceneRect(named("btnA")), "color button");
}

void WSGDamageSceneTest::blitterDamage_repaintsWholeBlurRegion()
{
    auto *blit = named("menuBlur");
    QVERIFY(blit);
    auto *behind = named("menuBehind");
    QVERIFY(behind);
    const QRect quad = sceneRect(blit);
    QVERIFY2(!quad.isEmpty(), "blitter has no scene rect");
    const int expansion = blit->property("damageExpansion").toInt();
    QVERIFY2(expansion > 0, "fixture must declare a sampling margin");

    for (int i = 0; i < 3; ++i)
        take();

    // A small change inside the blur's reach must repaint the whole blur item
    // (the region the blit copies from the framebuffer), not just the changed
    // rect: a partial refresh would leave stale content in the rest of the
    // copy. The sampling margin only dilates the damage inside the item.
    behind->setProperty("color", QColor("#33cc66"));
    const Snapshot snap = take();

    expectCovers(snap, quad, "blur item repaint");
}

    QStringList damageSceneTestFunctionNames()
{
    QStringList names;
    const QMetaObject *meta = &WSGDamageSceneTest::staticMetaObject;
    for (int i = meta->methodOffset(); i < meta->methodCount(); ++i) {
        const QMetaMethod method = meta->method(i);
        if (method.methodType() == QMetaMethod::Slot)
            names << QString::fromLatin1(method.name());
    }
    return names;
}

int runDamageSceneTests(int argc, char **argv)
{
    WSGDamageSceneTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "scenetest.moc"
