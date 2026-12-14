// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wlr_fwd.h>
#include "wglobal.h"

#include <QObject>

Q_MOC_INCLUDE("winputpopupsurface.h")

WAYLIB_SERVER_BEGIN_NAMESPACE
class WServer;
class WSeat;
class WInputDevice;
class WInputMethodV2;
class WInputMethodHelperPrivate;
class WInputMethodManagerV2;
class WTextInputManagerV1;
class WTextInputManagerV2;
class WTextInputManagerV3;
class WVirtualKeyboardManagerV1;
class WInputPopupSurface;
class WTextInput;
class WSurface;
class WAYLIB_SERVER_EXPORT WInputMethodHelper : public QObject, public WObject
{
    Q_OBJECT
    W_DECLARE_PRIVATE(WInputMethodHelper)

public:
    struct Protocols
    {
        WInputMethodManagerV2 *inputMethod = nullptr;
        WTextInputManagerV1 *textInputV1 = nullptr;
        WTextInputManagerV2 *textInputV2 = nullptr;
        WTextInputManagerV3 *textInputV3 = nullptr;
        WVirtualKeyboardManagerV1 *virtualKeyboard = nullptr;
    };

    explicit WInputMethodHelper(WServer *server, WSeat *seat, const Protocols &protocols);
    ~WInputMethodHelper() override;

    WSurface *textInputFocusSurface() const;
    QRect textInputCursorRect() const;

    // Returns true when the seat's current keyboard grab is the one installed by this helper.
    bool isActiveKeyboardGrabOwner() const;

Q_SIGNALS:
    void inputPopupSurfaceV2Added(WInputPopupSurface *popupSurface);
    void inputPopupSurfaceV2Removed(WInputPopupSurface *popupSurface);
    void textInputCursorRectChanged(QRect cursorRect);

private:
    const QList<WInputDevice *> &virtualKeyboards() const;
    void handleNewTI(WTextInput *ti);
    void handleNewIMV2(wlr_input_method_v2 *imv2);
    void handleNewKGV2(wlr_input_method_keyboard_grab_v2 *kgv2);
    void handleNewIPSV2(wlr_input_popup_surface_v2 *ipsv2);
    void handleNewVKV1(wlr_virtual_keyboard_v1 *vkv1);
    void updateAllPopupSurfaces(QRect cursorRect);
    void updatePopupSurface(WInputPopupSurface *popup, QRect cursorRect);
    void notifyLeave();
    void resendKeyboardFocus();
    void handleKeyboardGrabBegin();
    void connectToTI(WTextInput *ti);
    void enableTextInput(WTextInput *ti);
    void disableTI(WTextInput *ti);
    void activateTextInput(WTextInput *ti);
    void handleTIEnabled();
    void handleTIDisabled();
    void handleTICommitted();
    void handleIMCommitted();
    void handleActiveIMDestroyed();
    WTextInput *focusedTextInput() const;
    WTextInput *enabledTextInput() const;
    void setEnabledTextInput(WTextInput *ti);
    WInputMethodV2 *inputMethod() const;
    void setInputMethod(WInputMethodV2 *im);
    wlr_input_method_keyboard_grab_v2 *activeKeyboardGrab() const;
    friend void handleKey(struct wlr_seat_keyboard_grab *grab, uint32_t time_msec, uint32_t key, uint32_t state);
    friend void handleModifiers(struct wlr_seat_keyboard_grab *grab, const struct wlr_keyboard_modifiers *modifiers);
};

WAYLIB_SERVER_END_NAMESPACE
