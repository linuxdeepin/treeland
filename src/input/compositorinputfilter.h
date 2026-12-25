// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wseat.h>

#include <QHash>
#include <QKeyEvent>
#include <QSet>

class SeatManager;
class InputContext;
class GestureManager;
class ShortcutController;
#include <functional>

WAYLIB_SERVER_BEGIN_NAMESPACE
class WServer;
class WRelativePointerManagerV1;
WAYLIB_SERVER_END_NAMESPACE

class IdleManager;
class Output;
class CaptureManager;
class OutputManager;
class ShortcutManagerV3;
class KeyboardShortcutsInhibitManagerV1;

WAYLIB_SERVER_USE_NAMESPACE

class CompositorInputFilter : public WSeatEventFilter
{
    Q_OBJECT
public:
    CompositorInputFilter(InputContext *context, QObject *parent,
                         IdleManager *idleManager, CaptureManager *captureManager,
                         OutputManager *outputManager);

    void setEnabled(bool enabled);
    void setAdmission(std::function<bool(WSeat *, QInputEvent *)> admission);
    void setGestureManager(GestureManager *gestures);
    void setController(ShortcutController *controller);
    void installRelativePointer(WServer *server, SeatManager *seatManager);
    void setShortcutProtocols(ShortcutManagerV3 *shortcuts,
                              KeyboardShortcutsInhibitManagerV1 *inhibitor);
    WSeat *currentEventSeat() const { return m_currentEventSeat; }

Q_SIGNALS:
    void modifierKeyReleased(QKeyEvent *event);

private:
    void trackSeat(WSeat *seat);
    bool beforeHandleEvent(WSeat *seat, WSurface *watched, QObject *shellObject,
                           QObject *eventObject, QInputEvent *event) override;
    bool acceptsEvent(WSeat *seat, QInputEvent *event) const;
    WRelativePointerManagerV1 *m_relativePointerManager = nullptr;
    bool beforeDisposeEvent(WSeat *seat, QWindow *window, QInputEvent *event) override;
    bool afterHandleEvent(WSeat *seat, WSurface *watched, QObject *shellObject,
                          QObject *eventObject, QInputEvent *event) override;
    bool unacceptedEvent(WSeat *seat, QWindow *window, QInputEvent *event) override;
    bool doGesture(QInputEvent *event);
    void handleLeftButtonStateChanged(const QInputEvent *event);
    void handleWhellValueChanged(const QInputEvent *event);
    Output *inputTargetOutput(WSeat *seat, QInputEvent *event) const;
    void onSeatDestroyed(QObject *object);

private:
    bool m_enabled = true;
    std::function<bool(WSeat *, QInputEvent *)> m_admission;
    GestureManager *m_gestures = nullptr;
    ShortcutController *m_controller = nullptr;
    InputContext *const m_context;
    IdleManager *m_idleManager = nullptr;
    CaptureManager *m_captureManager = nullptr;
    OutputManager *m_outputManager = nullptr;
    ShortcutManagerV3 *m_shortcutManager = nullptr;
    KeyboardShortcutsInhibitManagerV1 *m_keyboardShortcutsInhibitManagerV1 = nullptr;
    // Presses consumed because their target screen was dark, per seat. Their
    // auto-repeats and releases stay swallowed even if the screen lights up in
    // between, so clients never see an unmatched event.
    struct SuppressedInput
    {
        QSet<uint32_t> keys;
        QSet<int> buttons;
        bool touchSequence = false;
    };
    QHash<WSeat *, SuppressedInput> m_suppressedInputs;
    WSeat *m_currentEventSeat = nullptr;
};
