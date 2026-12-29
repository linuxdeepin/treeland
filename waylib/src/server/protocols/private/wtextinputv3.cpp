// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "wtextinputv3_p.h"
#include "winputmethodv2_p.h"
#include "wseat.h"
#include "wtoplevelsurface.h"
#include "wtools.h"
#include "private/wglobal_p.h"
#include "wscoplistener.h"
#include "wayliblogging.h"

#include <wlr_all.h>

#include <QQmlInfo>
WAYLIB_SERVER_BEGIN_NAMESPACE
class Q_DECL_HIDDEN WTextInputManagerV3Private : public WObjectPrivate
{
public:
    WTextInputManagerV3Private(WTextInputManagerV3 *qq)
        : WObjectPrivate(qq)
    {}
    W_DECLARE_PUBLIC(WTextInputManagerV3)

    QList<WTextInputV3 *> textInputs;
};

WTextInputManagerV3::WTextInputManagerV3(QObject *parent)
    : QObject(parent)
    , WObject(*new WTextInputManagerV3Private(this))
{ }

QByteArrayView WTextInputManagerV3::interfaceName() const
{
    return "zwp_text_input_manager_v3";
}

wlr_text_input_manager_v3 *WTextInputManagerV3::handle() const
{
    return nativeInterface<wlr_text_input_manager_v3>();
}

void WTextInputManagerV3::create(WServer *server)
{
    W_D(WTextInputManagerV3);
    auto manager = wlr_text_input_manager_v3_create(server->handle());
    Q_ASSERT(manager);
    m_handle = manager;
    listeners()->add(&manager->events.new_text_input, this,
        [this, d] (wlr_text_input_v3 *w_text_input_v3) {
        auto ti = new WTextInputV3(w_text_input_v3, this);
        d->textInputs.append(ti);
        Q_EMIT this->newTextInput(ti);
        // Listen on the native destroy signal: notify observers (the IME
        // helper watches entityAboutToDestroy), drop it from the list and
        // delete the wrapper. removeListeners detaches this node from the
        // signal first — wlr_text_input_destroy asserts an empty destroy
        // listener list right after emitting. The synchronous delete runs
        // inside the emission, so ~WTextInputV3 disconnects the remaining
        // enable/disable/commit listeners before wlroots asserts those
        // lists are empty too.
        ti->listeners(this)->add(&w_text_input_v3->events.destroy, this,
            [this, d, ti] (void *) {
            ti->removeListeners(this);
            Q_EMIT ti->entityAboutToDestroy();
            d->textInputs.removeOne(ti);
            delete ti;
        });
    });
}

void WTextInputManagerV3::destroy([[maybe_unused]] WServer *server)
{
    W_D(WTextInputManagerV3);
    for (auto *ti : std::as_const(d->textInputs)) {
        Q_EMIT ti->entityAboutToDestroy();
        ti->deleteLater();
    }
    d->textInputs.clear();
    if (ownsSocket() && m_handle)
        wlr_text_input_manager_v3_destroy(nativeInterface<wlr_text_input_manager_v3>(), false);

    m_handle = nullptr;
}

wl_global *WTextInputManagerV3::global() const
{
    if (!m_handle)
        return nullptr;

    return handle()->global;
}

class Q_DECL_HIDDEN WTextInputV3Private : public WTextInputPrivate
{
public:
    W_DECLARE_PUBLIC(WTextInputV3)
    WTextInputV3Private(wlr_text_input_v3 *h, WTextInputV3 *qq)
        : WTextInputPrivate(qq)
        , handle(h)
    {
        Q_ASSERT(h);
    }
    wlr_text_input_v3 *handle = nullptr;
    // Whether the client shows composing text, i.e. the last preedit it was
    // sent is not empty.
    bool hasPreedit = false;

    wl_client *waylandClient() const override
    {
        return wl_resource_get_client(handle->resource);
    }

};

WTextInputV3::WTextInputV3(wlr_text_input_v3 *h, QObject *parent)
    : WTextInput(*new WTextInputV3Private(h, this), parent)
{
    W_D(WTextInputV3);
    // Both requests end the previous session: enable resets the state of the
    // preedit_string event as well.
    listeners()->add(&h->events.enable, this, [this, d] (void *) {
        d->hasPreedit = false;
        Q_EMIT enabled();
    });
    listeners()->add(&h->events.disable, this, [this, d] (void *) {
        d->hasPreedit = false;
        Q_EMIT disabled();
    });
    listeners()->add(&h->events.commit, this, &WTextInputV3::committed);
}

WTextInputV3::~WTextInputV3()
{
    teardown();
}

WSeat *WTextInputV3::seat() const
{
    return WSeat::fromHandle(handle()->seat);
}

WSurface *WTextInputV3::focusedSurface() const
{
    return WSurface::fromHandle(handle()->focused_surface);
}

QString WTextInputV3::surroundingText() const
{
    return handle()->current.surrounding.text;
}

int WTextInputV3::surroundingCursor() const
{
    return handle()->current.surrounding.cursor;
}

int WTextInputV3::surroundingAnchor() const
{
    return handle()->current.surrounding.anchor;
}

IME::ChangeCause WTextInputV3::textChangeCause() const
{
    return IME::ChangeCause(handle()->current.text_change_cause);
}

IME::ContentHints WTextInputV3::contentHints() const
{
    return IME::ContentHints(handle()->current.content_type.hint);
}

IME::ContentPurpose WTextInputV3::contentPurpose() const
{
    return IME::ContentPurpose(handle()->current.content_type.purpose);
}

QRect WTextInputV3::cursorRect() const
{
    return WTools::fromWLRBox(&handle()->current.cursor_rectangle);
}

IME::Features WTextInputV3::features() const
{
    return IME::Features(handle()->current.features);
}

bool WTextInputV3::isEnabled() const
{
    return handle()->current_enabled;
}

wlr_text_input_v3 *WTextInputV3::handle() const
{
    W_DC(WTextInputV3);

    return d->handle;
}

void WTextInputV3::sendEnter(WSurface *surface)
{
    Q_ASSERT(surface);
    if (!surface)
        return;

    auto *targetSurface = surface->handle();
    auto *focusedSurface = handle()->focused_surface;
    if (focusedSurface == targetSurface)
        return;

    if (focusedSurface)
        sendLeave();

    wlr_text_input_v3_send_enter(handle(), targetSurface);
}

void WTextInputV3::sendLeave()
{
    W_D(WTextInputV3);
    if (handle()->focused_surface) {
        // The client must drop its composing text when it loses focus, but some
        // clients keep the last preedit rendered when they only receive leave.
        // fcitx5 clears its own preedit without sending an empty one, so clear
        // it here explicitly while the client is still listening. Skip it once
        // the client disabled: that would be a state update outside an active
        // input session. Skip it as well when there is nothing to clear, see
        // handleIMCommitted().
        if (handle()->current_enabled && d->hasPreedit) {
            sendPreeditString(QString(), 0, 0);
            sendDone();
        }
        wlr_text_input_v3_send_leave(handle());
    }
}

void WTextInputV3::sendPreeditString(const QString &text, qint32 cursor_begin, qint32 cursor_end)
{
    W_D(WTextInputV3);
    d->hasPreedit = !text.isEmpty();
    wlr_text_input_v3_send_preedit_string(handle(), qPrintable(text), cursor_begin, cursor_end);
}

void WTextInputV3::sendCommitString(const QString &text)
{
    wlr_text_input_v3_send_commit_string(handle(), qPrintable(text));
}

void WTextInputV3::sendDeleteSurroundingText(quint32 before_length, quint32 after_length)
{
    wlr_text_input_v3_send_delete_surrounding_text(handle(), before_length, after_length);
}

void WTextInputV3::sendDone()
{
    wlr_text_input_v3_send_done(handle());
}

void WTextInputV3::handleIMCommitted(WInputMethodV2 *im)
{
    W_D(WTextInputV3);
    // A commit replaces the whole state, and the initial preedit is empty:
    // fcitx5 only ever sends a non-empty set_preedit_string, so an empty preedit
    // here means "clear it". Forwarding only non-empty preedits would leave the
    // client rendering stale composing text that no later key can remove.
    //
    // Without composing text there is nothing to clear, and the event is not
    // harmless: a preedit_string replaces the selected text of the client.
    // fcitx5 answers every done with an empty commit, so the client would get
    // one each time it reports a new cursor rectangle, e.g. while the user
    // selects text.
    const QString preedit = im->preeditString();
    if (!preedit.isEmpty() || d->hasPreedit)
        sendPreeditString(preedit, im->preeditCursorBegin(), im->preeditCursorEnd());
    if (!im->commitString().isEmpty()) {
        sendCommitString(im->commitString());
    }
    if (im->deleteSurroundingBeforeLength() || im->deleteSurroundingAfterLength()) {
        sendDeleteSurroundingText(im->deleteSurroundingBeforeLength(), im->deleteSurroundingAfterLength());
    }
    sendDone();
}
WAYLIB_SERVER_END_NAMESPACE
