// Copyright (C) 2024-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

import QtQuick
import Treeland

Item {
    id: root
    required property WorkspaceModel workspace
    required property QtObject output

    width: output.outputItem.width
    height: output.outputItem.height
    clip: true

    function shouldProxy(surface) {
        return surface.ownsOutput === output
            && !surface.minimized
            && !surface.isIMCandidatePanel
            && !surface.isSnapMask
            && !surface.isCaptureMask
            && surface.surfaceRole !== SurfaceWrapper.PrivilegedOverlay
    }

    Repeater {
        model: workspace
        delegate: Loader {
            id: loader

            required property SurfaceWrapper surface
            required property int orderIndex

            x: surface.x - output.outputItem.x
            y: surface.y - output.outputItem.y
            z: orderIndex
            active: root.shouldProxy(surface)
            sourceComponent: SurfaceProxy {
                surface: loader.surface
                fullProxy: true
            }
        }
    }
    Repeater {
        model: root.workspace.workspaceManager.showOnAllWorkspaceModel
        delegate: Loader {
            id: allLoader

            required property SurfaceWrapper surface
            required property int orderIndex

            x: surface.x - output.outputItem.x
            y: surface.y - output.outputItem.y
            z: orderIndex
            active: root.shouldProxy(surface)
            sourceComponent: SurfaceProxy {
                surface: allLoader.surface
                fullProxy: true
            }
        }
    }
}
