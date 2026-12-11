// Copyright (C) 2023-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

#include <wlr_fwd.h>
#include <wglobal.h>
#include <woutput.h>
#include <wrenderhelper.h>
#include <wlr_all.h>

#include <QObject>
#include <QHash>
#include <QList>
#include <QQuickRenderTarget>
#include <QSGRendererInterface>

QT_BEGIN_NAMESPACE
class QOpenGLContext;
class QWindow;
class QQuickRenderControl;
QT_END_NAMESPACE

struct pixman_region32;
typedef QVarLengthArray<wlr_output_layer_state> wlr_output_layer_state_array;

WAYLIB_SERVER_BEGIN_NAMESPACE

class WBufferRenderer;
class WOutputLayer;
class WOutputHelperPrivate;
class WAYLIB_SERVER_EXPORT WOutputHelper : public QObject, public WObject
{
    Q_OBJECT
    W_DECLARE_PRIVATE(WOutputHelper)
    Q_PROPERTY(bool contentIsDirty READ contentIsDirty NOTIFY contentIsDirtyChanged)
    Q_PROPERTY(bool needsFrame READ needsFrame FINAL)

public:
    explicit WOutputHelper(WOutput *output, QObject *parent = nullptr);

    WOutput *output() const;
    QWindow *outputWindow() const;

    WRenderHelper::RenderTarget acquireRenderTarget(QQuickRenderControl *rc,
                                                    wlr_swapchain **swapchain = nullptr);
    WRenderHelper::RenderTarget lastRenderTarget();

    void setBuffer(wlr_buffer *buffer);
    wlr_buffer *buffer() const;


    void setDamage(const pixman_region32 *damage);
    const pixman_region32 *damage() const;
    void setLayers(const wlr_output_layer_state_array &layers);
    bool commit();
    bool testCommit();
    bool testCommit(wlr_buffer *buffer, const wlr_output_layer_state_array &layers);

    enum CommitStage {
        BeforeCommitStage,
        AfterCommitStage
    };

    struct ExtraState : std::shared_ptr<wlr_output_state> {
        ExtraState()
            : std::shared_ptr<wlr_output_state>(
                []() {
                    auto* state = new wlr_output_state;
                    wlr_output_state_init(state);
                    return state;
                }(),
                [](wlr_output_state* s) {
                    if (s) {
                        wlr_output_state_finish(s);
                        delete s;
                    }
                }
            ) {}
        ExtraState(const std::shared_ptr<wlr_output_state>& ptr)
            : std::shared_ptr<wlr_output_state>(ptr) {}
        ExtraState(std::nullptr_t) : std::shared_ptr<wlr_output_state>(nullptr) {}
    };

    using CommitJobWithState = std::function<void(bool success, ExtraState committedState)>;
    void scheduleCommitJob(CommitJobWithState job, CommitStage stage);

    // What a real (buffer-bearing) commit is putting on screen, set by the
    // render window's OutputHelper before commit() runs the after-commit jobs
    // so a scheduleCommitJob(AfterCommitStage) callback can read exactly what
    // reached the output without walking the scene. The renderers are not
    // owned and may be destroyed; readers that hold the pointers across frames
    // should copy them into QPointers.
    struct CommitRenderInfo {
        WBufferRenderer *buffer = nullptr;
        QList<WOutputLayer *> layers;
        QHash<WOutputLayer *, WBufferRenderer *> layerBuffers;
    };
    void setCommitRenderInfo(const CommitRenderInfo &info);
    CommitRenderInfo commitRenderInfo() const;
    bool setExtraState(ExtraState state);
    ExtraState extraState() const;

    bool contentIsDirty() const;
    bool needsFrame() const;
    bool framePending() const;
    bool willBeEnabled() const;

    void invalidate();
    void resetState();
    void update();
    void scheduleFrame();

protected:
    WOutputHelper(WOutput *output, bool contentIsDirty, QObject *parent = nullptr);

Q_SIGNALS:
    void contentIsDirtyChanged();
};

WAYLIB_SERVER_END_NAMESPACE
