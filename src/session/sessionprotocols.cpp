// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "sessionprotocols.h"
#include "session.h"
#include "sessionworkspace.h"
#include "core/waylandserver.h"
#include "core/rootsurfacecontainer.h"
#include "surface/surfacewrapper.h"
#include "output/output.h"
#include "common/treelandlogging.h"
#include "modules/appearance/appearanceinterfacev1.h"
#include "modules/appearance/appearancemanagerinterfacev1.h"
#include "modules/personalization/personalizationmanagerinterfacev1.h"
#include "modules/decoration/decorationmanagerinterfacev1.h"
#include "modules/window-transition/windowtransitionmanagerinterfacev1.h"

#include <wlr_all.h>

#include <wextforeigntoplevellistv1.h>
#include <wextimagecapturesourcev1impl.h>
#include <wsurfaceitem.h>
#include <wsocket.h>
#include <wscoplistener.h>
#include <wxdgshell.h>
#include <wlayershell.h>
#include <wxdgdecorationmanager.h>
#include <wxdgdialogmanagerv1.h>
#include <wxdgtopleveltagmanager.h>

WAYLIB_SERVER_USE_NAMESPACE

namespace {
constexpr uint32_t ExtDataControlManagerVersion = 1;

// Session closes client resources before detaching its socket-owned managers.
template<auto Create, auto Destroy>
class NativeSessionProtocol : public QObject, public WServerInterface
{
protected:
    using Native = std::remove_pointer_t<std::invoke_result_t<decltype(Create), wl_display *>>;

public:
    explicit NativeSessionProtocol(QByteArrayView name) : m_name(name) {}
    QByteArrayView interfaceName() const override { return m_name; }
protected:
    void create(WServer *server) override { m_handle = Create(server->handle()); }
    void destroy(WServer *) override
    {
        if (ownsSocket() && m_handle)
            Destroy(nativeInterface<Native>(), false);

        m_handle = nullptr;
    }
    wl_global *global() const override
    {
        auto *native = nativeInterface<Native>();
        return native ? native->global : nullptr;
    }
private:
    const QByteArrayView m_name;
};

template<auto Create, auto Destroy, auto SetPaused>
class SessionCaptureProtocol final : public NativeSessionProtocol<Create, Destroy>
{
    using Protocol = NativeSessionProtocol<Create, Destroy>;
    using Native = typename Protocol::Native;

public:
    SessionCaptureProtocol(Session *owner, QByteArrayView name)
        : Protocol(name)
        , m_owner(owner)
    {
        QObject::connect(owner, &Session::activeChanged, this, &SessionCaptureProtocol::setActive);
    }

protected:
    void create(WServer *server) override
    {
        Protocol::create(server);
        setActive(m_owner && m_owner->isActive());
    }

private:
    void setActive(bool active)
    {
        if (auto *manager = this->template nativeInterface<Native>())
            SetPaused(manager, !active);
    }

    const QPointer<Session> m_owner;
};

wlr_ext_data_control_manager_v1 *createExtDataControl(wl_display *display)
{
    return wlr_ext_data_control_manager_v1_create(display, ExtDataControlManagerVersion);
}

wlr_ext_image_copy_capture_manager_v1 *createImageCopyCapture(wl_display *display)
{
    return wlr_ext_image_copy_capture_manager_v1_create(display, 1);
}

wlr_ext_output_image_capture_source_manager_v1 *createOutputCaptureSource(wl_display *display)
{
    return wlr_ext_output_image_capture_source_manager_v1_create(display, 1);
}

wlr_ext_foreign_toplevel_image_capture_source_manager_v1 *createToplevelCaptureSource(wl_display *display)
{
    return wlr_ext_foreign_toplevel_image_capture_source_manager_v1_create(display, 1);
}

class SessionToplevelCapture final
    : public NativeSessionProtocol<createToplevelCaptureSource, wlr_ext_foreign_toplevel_image_capture_source_manager_v1_destroy>, public WObject
{
public:
    explicit SessionToplevelCapture(Session *owner)
        : NativeSessionProtocol("ext_foreign_toplevel_image_capture_source_manager_v1")
        , m_owner(owner)
        , m_root(WaylandServer::instance()->rootSurfaceContainer())
    {}
    ~SessionToplevelCapture() override { teardown(); }
protected:
    void create(WServer *server) override
    {
        NativeSessionProtocol::create(server);
        auto *manager = nativeInterface<wlr_ext_foreign_toplevel_image_capture_source_manager_v1>();
        if (manager)
            listeners()->add(&manager->events.new_request, this, &SessionToplevelCapture::capture);
    }
private:
    void capture(wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *request);
    const QPointer<Session> m_owner;
    RootSurfaceContainer *const m_root;
};

void SessionToplevelCapture::capture(wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request *request)
{
    // Rejected requests still need an inert source resource for the client's new ID.
    if (!request)
        return;

    auto *list = m_owner ? m_owner->toplevelList() : nullptr;
    auto *toplevel = list && request->toplevel_handle
        && m_owner->ownsClient(WClient::get(request->client))
        ? list->findSurfaceByHandle(request->toplevel_handle) : nullptr;
    auto *surfaceWrapper = toplevel ? m_root->getSurface(toplevel) : nullptr;
    if (!surfaceWrapper || surfaceWrapper->session() != m_owner.data()) {
        wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(request, nullptr);
        return;
    }

    WSurfaceItem *surfaceItem = surfaceWrapper->surfaceItem();
    if (!surfaceItem) {
        qCWarning(lcTlCapture) << "Could not get WSurfaceItem from SurfaceWrapper";
        wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(request, nullptr);
        return;
    }

    WSurfaceItemContent *surfaceContent = surfaceItem->findItemContent();
    if (!surfaceContent) {
        qCWarning(lcTlCapture) << "Could not find WSurfaceItemContent";
        wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(request, nullptr);
        return;
    }

    qCDebug(lcTlCapture) << "Found WSurfaceItemContent for capture:"
             << "size=" << surfaceContent->size()
             << "implicitSize=" << QSizeF(surfaceContent->implicitWidth(), surfaceContent->implicitHeight())
             << "isTextureProvider=" << surfaceContent->isTextureProvider();

    auto *output = surfaceWrapper->ownsOutput() ? surfaceWrapper->ownsOutput()->output() : nullptr;
    if (!output) {
        qCWarning(lcTlCapture) << "Could not get WOutput from SurfaceWrapper";
        wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(request, nullptr);
        return;
    }

    auto *imageCaptureSource = new WExtImageCaptureSourceV1Impl(surfaceContent, output);

    imageCaptureSource->setParent(surfaceWrapper);

    bool success = wlr_ext_foreign_toplevel_image_capture_source_manager_v1_request_accept(
        request, imageCaptureSource->handle());

    if (!success) {
        qCWarning(lcTlCapture) << "Failed to accept foreign toplevel image capture request";
        delete imageCaptureSource;
    }
}

// The native factory creates both globals together. Each advertised interface
// has one wrapper; export/import tokens share only this Session's registry.
struct SessionForeignRegistry
{
    wlr_xdg_foreign_v2 *acquire(WServer *server)
    {
        if (!native) {
            registry = wlr_xdg_foreign_registry_create(server->handle());
            if (!registry)
                return nullptr;
            native = wlr_xdg_foreign_v2_create(server->handle(), registry);
            if (!native) {
                wlr_xdg_foreign_registry_destroy(registry, false);
                registry = nullptr;
                return nullptr;
            }
        }

        ++users;
        return native;
    }

    void release(bool destroyNative)
    {
        Q_ASSERT(users > 0);
        if (--users != 0)
            return;

        if (destroyNative) {
            wlr_xdg_foreign_v2_destroy(native, false);
            wlr_xdg_foreign_registry_destroy(registry, false);
        }

        native = nullptr;
        registry = nullptr;
    }

    wlr_xdg_foreign_v2 *native = nullptr;
    wlr_xdg_foreign_registry *registry = nullptr;
    int users = 0;
};

class SessionForeignInterface final : public QObject, public WServerInterface
{
public:
    enum Endpoint { Exporter, Importer };
    SessionForeignInterface(std::shared_ptr<SessionForeignRegistry> registry, Endpoint endpoint)
        : m_registry(std::move(registry))
        , m_endpoint(endpoint)
    {}
    QByteArrayView interfaceName() const override
    {
        return m_endpoint == Exporter ? "zxdg_exporter_v2" : "zxdg_importer_v2";
    }
protected:
    void create(WServer *server) override { m_handle = m_registry->acquire(server); }
    void destroy(WServer *) override
    {
        if (m_handle)
            m_registry->release(ownsSocket() != nullptr);

        m_handle = nullptr;
    }
    wl_global *global() const override
    {
        auto *native = nativeInterface<wlr_xdg_foreign_v2>();
        if (!native)
            return nullptr;

        return m_endpoint == Exporter ? native->exporter.global : native->importer.global;
    }
private:
    const std::shared_ptr<SessionForeignRegistry> m_registry;
    const Endpoint m_endpoint;
};
}

SessionProtocols::SessionProtocols(Session *session)
    : SessionComponent(session)
{
    session->sessionWorkspace()->installProtocol();
    session->attachInterface(new NativeSessionProtocol<wlr_data_device_manager_create,
                                                       wlr_data_device_manager_destroy>("wl_data_device_manager"));
    session->attachInterface(new NativeSessionProtocol<wlr_primary_selection_v1_device_manager_create,
                                                       wlr_primary_selection_v1_device_manager_destroy>("zwp_primary_selection_device_manager_v1"));
    session->attachInterface(new NativeSessionProtocol<wlr_data_control_manager_v1_create,
                                                       wlr_data_control_manager_v1_destroy>("zwlr_data_control_manager_v1"));
    session->attachInterface(new NativeSessionProtocol<createExtDataControl,
                                                       wlr_ext_data_control_manager_v1_destroy>("ext_data_control_manager_v1"));
    auto foreignRegistry = std::make_shared<SessionForeignRegistry>();
    session->attachInterface(new SessionForeignInterface(foreignRegistry, SessionForeignInterface::Exporter));
    session->attachInterface(new SessionForeignInterface(foreignRegistry, SessionForeignInterface::Importer));
    session->attachInterface(new SessionCaptureProtocol<wlr_screencopy_manager_v1_create,
                                                        wlr_screencopy_manager_v1_destroy,
                                                        wlr_screencopy_manager_v1_set_paused>(session, "zwlr_screencopy_manager_v1"));
    session->attachInterface(new SessionCaptureProtocol<createImageCopyCapture,
                                                        wlr_ext_image_copy_capture_manager_v1_destroy,
                                                        wlr_ext_image_copy_capture_manager_v1_set_paused>(session, "ext_image_copy_capture_manager_v1"));
    session->attachInterface(new NativeSessionProtocol<createOutputCaptureSource,
                                                       wlr_ext_output_image_capture_source_manager_v1_destroy>("ext_output_image_capture_source_manager_v1"));
    session->attachInterface(new SessionToplevelCapture(session));

    m_xdgShell = new WXdgShell(5);
    session->attachInterface(m_xdgShell);

    m_layerShell = new WLayerShell(m_xdgShell);
    session->attachInterface(m_layerShell);

    m_xdgDecoration = new WXdgDecorationManager;
    session->attachInterface(m_xdgDecoration);

    m_xdgDialog = new WXdgDialogManagerV1;
    session->attachInterface(m_xdgDialog);

    m_xdgTags = new WXdgToplevelTagManagerV1;
    session->attachInterface(m_xdgTags);

    m_personalization = new PersonalizationManagerInterfaceV1(session);
    session->attachInterface(m_personalization);
    session->attachInterface(new AppearanceInterfaceV1(session->config(), session));
    session->attachInterface(new AppearanceManagerInterfaceV1(session->config(), session));

    m_windowTransitions = new WindowTransitionManagerInterfaceV1;
    session->attachInterface(m_windowTransitions);

    m_decoration = new DecorationManagerInterfaceV1;
    session->attachInterface(m_decoration);
}

WXdgShell *SessionProtocols::xdgShell() const
{
    return m_xdgShell;
}

WLayerShell *SessionProtocols::layerShell() const
{
    return m_layerShell;
}

WXdgDecorationManager *SessionProtocols::xdgDecoration() const
{
    return m_xdgDecoration;
}

WXdgDialogManagerV1 *SessionProtocols::xdgDialog() const
{
    return m_xdgDialog;
}

WXdgToplevelTagManagerV1 *SessionProtocols::xdgTags() const
{
    return m_xdgTags;
}

PersonalizationManagerInterfaceV1 *SessionProtocols::personalization() const
{
    return m_personalization;
}

DecorationManagerInterfaceV1 *SessionProtocols::decoration() const
{
    return m_decoration;
}

WindowTransitionManagerInterfaceV1 *SessionProtocols::windowTransitions() const
{
    return m_windowTransitions;
}
