// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only
#pragma once

#include "interfaces/multitaskviewinterface.h"

#include <QAbstractListModel>
#include <QQuickItem>
#include <QPointer>
#include <Qt>

Q_MOC_INCLUDE("surface/surfacecontainer.h")
Q_MOC_INCLUDE("workspace/workspacemodel.h")
Q_MOC_INCLUDE("output/output.h")
class DesktopEnvironment;
Q_MOC_INCLUDE("desktop/desktopenvironment.h")
class SurfaceListModel;
class SurfaceWrapper;
class WorkspaceModel;
class Output;

class Multitaskview : public QQuickItem, public IMultitaskView
{
    Q_OBJECT
    QML_ELEMENT
    Q_INTERFACES(IMultitaskView)
    Q_PROPERTY(DesktopEnvironment *desktop READ desktop WRITE setDesktop NOTIFY desktopChanged REQUIRED FINAL)
    Q_PROPERTY(Status status READ status NOTIFY actionFinished FINAL)
    Q_PROPERTY(ActiveReason activeReason READ activeReason NOTIFY activeReasonChanged FINAL)
    Q_PROPERTY(qreal partialFactor READ partialFactor NOTIFY partialFactorChanged FINAL)

public:
    enum Status
    {
        Uninitialized,
        Initialized,
        Active,
        Exited
    };
    Q_ENUM(Status)

    enum ActiveReason
    {
        ShortcutKey = IMultitaskView::ShortcutKey,
        Gesture = IMultitaskView::Gesture,
    };
    Q_ENUM(ActiveReason)

    enum ZOrder
    {
        Background = -1,
        Overlay = 1,
        FloatingItem = 2
    };
    Q_ENUM(ZOrder)

    Multitaskview(QQuickItem *parent = nullptr);

    DesktopEnvironment *desktop() const;
    void setDesktop(DesktopEnvironment *desktop);
    void setStatus(IMultitaskView::Status status) override;
    void toggleMultitaskView(IMultitaskView::ActiveReason reason) override;
    void immediatelyExit() override;
    Status status() const;
    void commitGesture(bool triggered) override;
    void switchSameApp(bool prev) override;
    void setStatus(Status status);
    void updatePartialFactor(qreal progress) override;
    ActiveReason activeReason() const;
    qreal partialFactor() const override;
    void setActiveReason(ActiveReason activeReason);

    // Returns the index (0-8) of the workspace that the Super+Shift shortcut moves the focused
    // window to, or -1 when the key is not that shortcut. Whether that workspace exists is up to
    // the caller.
    Q_INVOKABLE int workspaceIndexForShortcut(quint32 nativeScanCode,
                                             int key,
                                             Qt::KeyboardModifiers modifiers) const;

    // True while keyboard focus is inside the view, which hasActiveFocus() cannot
    // report: Qt marks only focus scopes with active focus.
    Q_INVOKABLE bool hasKeyboardFocus() const;

Q_SIGNALS:
    void desktopChanged();
    void actionFinished();
    void activeReasonChanged();
    void partialFactorChanged();
    void aboutToExit(); // Focus has been handled, waiting for exit
    void sameAppSwitchRequested(bool prev);
    // Focus moved to a container that still contains the view, which stays open.
    void keyboardFocusLostToContainer();

public Q_SLOTS:
    void exit(SurfaceWrapper *surface = nullptr, bool immediately = false, bool restoreFocus = true);
    void enter(ActiveReason reason);

private:
    // Exits the multitask view when keyboard focus moves to an item that is not
    // part of this view (for example another compositor overlay).
    void onActiveFocusItemChanged();
    // Queued: the grid that lost the focus is still being destroyed when it is detected.
    void notifyKeyboardFocusLostToContainer();

    QPointer<DesktopEnvironment> m_desktop;
    Status m_status;
    ActiveReason m_activeReason;
    qreal m_partialFactor{ 0.0 };
    bool m_gestureCommitted{ false };
};

class MultitaskviewSurfaceModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(WorkspaceModel* workspace READ workspace WRITE setWorkspace NOTIFY workspaceChanged REQUIRED FINAL)
    Q_PROPERTY(QRectF layoutArea READ layoutArea WRITE setLayoutArea NOTIFY layoutAreaChanged REQUIRED FINAL)
    Q_PROPERTY(bool modelReady READ modelReady NOTIFY modelReadyChanged FINAL)
    Q_PROPERTY(uint rows READ rows NOTIFY rowsChanged FINAL)
    Q_PROPERTY(qreal contentHeight READ contentHeight NOTIFY contentHeightChanged FINAL)
    Q_PROPERTY(Output *output READ output WRITE setOutput NOTIFY outputChanged FINAL)
    Q_PROPERTY(bool active READ isActive WRITE setActive NOTIFY activeChanged FINAL)
    Q_PROPERTY(uint count READ count NOTIFY countChanged FINAL)

    struct SurfaceModelData
    {
        SurfaceWrapper *wrapper{ nullptr };
        QRectF geometry{};
        bool padding{ false };
        bool minimized{ false };
        int upIndex{ 0 };
        int downIndex{ 0 };
        int leftIndex{ 0 };
        int rightIndex{ 0 };

        QRectF pendingGeometry{};
        bool pendingPadding{ false };
        int zorder{ 0 };
        int pendingUpIndex;
        int pendingDownIndex;
        int pendingLeftIndex;
        int pendingRightIndex;

        void commit()
        {
            geometry = pendingGeometry;
            padding = pendingPadding;
            upIndex = pendingUpIndex;
            downIndex = pendingDownIndex;
            leftIndex = pendingLeftIndex;
            rightIndex = pendingRightIndex;
        }
    };

    using ModelDataPtr = std::shared_ptr<SurfaceModelData>;

public:
    MultitaskviewSurfaceModel(QObject *parent = nullptr);
    void initializeModel();

    enum SurfaceModelRole
    {
        SurfaceWrapperRole = Qt::UserRole + 1,
        GeometryRole,
        PaddingRole,
        ZOrderRole,
        MinimizedRole,
        UpIndexRole,
        DownIndexRole,
        LeftIndexRole,
        RightIndexRole
    };
    Q_ENUM(SurfaceModelRole)

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QModelIndex index(int row,
                      int column = 0,
                      const QModelIndex &parent = QModelIndex()) const override;
    bool modelReady() const;

    Q_INVOKABLE void calcLayout();
    Q_INVOKABLE void updateZOrder();
    Q_INVOKABLE uint prevSameAppIndex(uint index);
    Q_INVOKABLE uint nextSameAppIndex(uint index);

    QRectF layoutArea() const;
    void setLayoutArea(const QRectF &newLayoutArea);

    uint rows() const;
    void setRows(uint newRows);

    WorkspaceModel *workspace() const;
    void setWorkspace(WorkspaceModel *newWorkspace);

    qreal contentHeight() const;

    Output *output() const;
    void setOutput(Output *newOutput);

    bool isActive() const;
    void setActive(bool active);

    uint count() const;

Q_SIGNALS:
    void surfaceListModelChanged();
    void layoutAreaChanged();
    void modelReadyChanged();
    void rowsChanged();
    void workspaceChanged();
    void contentHeightChanged();
    void outputChanged();
    void activeChanged();
    void countChanged();

private:
    bool tryLayout(const QList<ModelDataPtr> &rawData, qreal rowH, bool ignoreOverlap = false);
    void calcDisplayPos(const QList<ModelDataPtr> &rawData);
    void doCalculateLayout(const QList<ModelDataPtr> &rawData);
    void doUpdateZOrder(const QList<ModelDataPtr> &rawData);
    std::pair<int, int> commitAndGetUpdateRange(const QList<ModelDataPtr> &rawData);
    void handleWrapperGeometryChanged();
    void handleWrapperSizeChanged();
    void handleWrapperOutputChanged();
    void handleMinimizedChanged();
    void handleSurfaceMappedChanged();
    void handleSurfaceAdded(SurfaceWrapper *surface);
    void handleSurfaceRemoved(SurfaceWrapper *surface);
    void addReadySurface(SurfaceWrapper *surface);
    bool removeReadySurface(SurfaceWrapper *surface);
    void monitorUnreadySurface(SurfaceWrapper *surface);
    void disconnectOutputSurfaceSignals(SurfaceWrapper *surface);
    void disconnectSurface(SurfaceWrapper *surface);
    bool surfaceReady(SurfaceWrapper *surface);
    QRectF surfaceGeometry(SurfaceWrapper *surface);
    bool laterActiveThan(SurfaceWrapper *a, SurfaceWrapper *b);
    void connectWorkspace(WorkspaceModel *workspace);
    void disconnectWorkspace(WorkspaceModel *workspace);

    QList<ModelDataPtr> m_data{};
    QRectF m_layoutArea{};
    QList<QList<ModelDataPtr>> m_rows{};
    qreal m_rowHeight{ 0 };
    qreal m_contentHeight{ 0 };
    bool m_modelReady{ false };
    bool m_active{ false };
    QList<ModelDataPtr> m_toBeInserted;
    WorkspaceModel *m_workspace = nullptr;
    Output *m_output = nullptr;
};
