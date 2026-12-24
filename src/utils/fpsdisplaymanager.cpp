// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "fpsdisplaymanager.h"
#include <QDateTime>
#include <QQuickWindow>
#include <QQuickItem>
#include <woutputrenderwindow.h>
#include <woutput.h>
#include <woutputviewport.h>

FpsDisplayManager::FpsDisplayManager(QObject *parent)
    : QObject(parent)
    , m_updateTimer(this)
{
    m_timer.start();

    m_updateTimer.setInterval(kUpdateIntervalMs);
    m_updateTimer.setSingleShot(false);
    connect(&m_updateTimer, &QTimer::timeout, this, &FpsDisplayManager::updateFps);

    updateRefreshAndInterval();
}

FpsDisplayManager::~FpsDisplayManager()
{
    m_updateTimer.stop();
    disconnectFrameSource();

    if (m_targetWindow) {
        disconnect(m_targetWindow, nullptr, this, nullptr);
    }
}

void FpsDisplayManager::setTargetWindow(QQuickWindow *window)
{
    if (m_targetWindow == window)
        return;

    if (m_targetWindow) {
        disconnect(m_targetWindow, nullptr, this, nullptr);
    }

    invalidateCache();
    disconnectFrameSource();
    m_targetWindow = window;

    if (m_targetWindow) {
        updateRefreshAndInterval();
        connect(m_targetWindow, &QQuickWindow::screenChanged,
                this, &FpsDisplayManager::onScreenChanged, Qt::UniqueConnection);

        // Connect to outputViewportInitialized so we can retry connecting the frame
        // source when the viewport is created after setTargetWindow (common at startup).
        if (auto renderWindow = qobject_cast<WOutputRenderWindow *>(m_targetWindow)) {
            connect(renderWindow, &WOutputRenderWindow::outputViewportInitialized,
                    this, &FpsDisplayManager::onOutputViewportInitialized, Qt::UniqueConnection);
        }
    }
}

void FpsDisplayManager::start()
{
    reset();
    updateRefreshAndInterval();

    // Connect to the output's bufferCommitted signal to count actual frames
    if (auto output = getOutputForWindow()) {
        connectFrameSource(output);
    }

    m_updateTimer.start();
}

void FpsDisplayManager::stop()
{
    m_updateTimer.stop();
    disconnectFrameSource();
}

void FpsDisplayManager::onFrameCommitted()
{
    ++m_frameCount;
}

void FpsDisplayManager::reset()
{
    m_currentFps = 0.0;
    m_maximumFps = 0.0;
    m_lastUpdateTime = m_timer.elapsed();
    m_frameCount = 0;

    updateFpsText();
}

void FpsDisplayManager::updateFps()
{
    qint64 currentTime = m_timer.elapsed();
    qint64 dt = currentTime - m_lastUpdateTime;
    if (dt <= 0)
        return;

    // Calculate actual frame rate from counted bufferCommitted signals
    qreal calculatedFps = m_frameCount * 1000.0 / dt;

    // Reset for next interval
    m_frameCount = 0;
    m_lastUpdateTime = currentTime;

    // Apply exponential smoothing to reduce fluctuations (15% new, 85% old)
    const qreal smoothingFactor = 0.15;
    if (m_currentFps == 0.0) {
        m_currentFps = calculatedFps;
    } else {
        m_currentFps = m_currentFps * (1.0 - smoothingFactor) + calculatedFps * smoothingFactor;
    }

    // Track observed maximum (no hard upper clamp — reflects actual peak)
    if (m_currentFps > m_maximumFps) {
        m_maximumFps = m_currentFps;
    }

    // Retry connecting the frame source if not yet connected (viewport may
    // have been created since the last attempt, e.g. after startup).
    if (m_updateTimer.isActive() && !m_connectedOutput) {
        if (auto output = getOutputForWindow()) {
            connectFrameSource(output);
            updateRefreshAndInterval();
        }
    }

    updateFpsText();
}

void FpsDisplayManager::detectDisplayRefreshRate()
{
    if (m_targetWindow) {
        if (auto output = getOutputForWindow()) {
            if (auto qwoutput = output->handle()) {
                // Use the output's current mode, not the EDID preferred mode,
                // so the expected refresh rate reflects the user's actual setting.
                if (auto mode = qwoutput->current_mode) {
                    int32_t refresh = mode->refresh;
                    if (refresh > 0) {
                        m_displayRefreshRate = qRound(refresh / 1000.0);
                    }
                }
            }
        }
    }

    // Environment variable override for debugging/testing
    QString envRefreshRate = qgetenv("TREELAND_REFRESH_RATE");
    if (!envRefreshRate.isEmpty()) {
        bool ok;
        int rate = envRefreshRate.toInt(&ok);
        if (ok && rate > 0 && rate <= 240) {
            m_displayRefreshRate = rate;
        }
    }
}

void FpsDisplayManager::updateFpsText()
{
    int current = currentFps();
    int maximum = maximumFps();

    if (current != m_lastReportedCurrentFps) {
        m_lastReportedCurrentFps = current;
        Q_EMIT currentFpsChanged();
    }

    if (maximum != m_lastReportedMaximumFps) {
        m_lastReportedMaximumFps = maximum;
        Q_EMIT maximumFpsChanged();
    }
}

void FpsDisplayManager::onScreenChanged(QScreen *screen)
{
    Q_UNUSED(screen);

    invalidateCache();
    int oldRate = m_displayRefreshRate;
    updateRefreshAndInterval();

    if (m_displayRefreshRate != oldRate) {
        m_currentFps = 0.0;
        m_frameCount = 0;
    }

    // Reconnect frame source to potentially new output
    if (m_updateTimer.isActive()) {
        if (auto output = getOutputForWindow()) {
            connectFrameSource(output);
        }
    }
}

void FpsDisplayManager::onOutputViewportInitialized()
{
    // A new output viewport was created — invalidate cache and retry connecting.
    invalidateCache();

    if (m_updateTimer.isActive() && !m_connectedOutput) {
        if (auto output = getOutputForWindow()) {
            connectFrameSource(output);
            updateRefreshAndInterval();
        }
    }
}

void FpsDisplayManager::updateRefreshAndInterval()
{
    int oldRate = m_displayRefreshRate;
    detectDisplayRefreshRate();

    if (m_displayRefreshRate != oldRate) {
        Q_EMIT refreshRateChanged();
    }
}

WOutput *FpsDisplayManager::findBestOutput(const QVector<WOutput*> &outputs) const
{
    if (outputs.isEmpty()) {
        return nullptr;
    }

    if (outputs.size() == 1) {
        return outputs.first();
    }

    for (auto output : outputs) {
        if (output && output->isEnabled()) {
            return output;
        }
    }

    WOutput *bestOutput = outputs.first();
    int maxRefreshRate = 0;

    for (auto output : outputs) {
        if (!output) continue;

        if (auto qwoutput = output->handle()) {
            if (auto mode = qwoutput->current_mode) {
                int refreshRate = qRound(mode->refresh / 1000.0);
                if (refreshRate > maxRefreshRate) {
                    maxRefreshRate = refreshRate;
                    bestOutput = output;
                }
            }
        }
    }

    return bestOutput;
}

void FpsDisplayManager::connectFrameSource(WOutput *output)
{
    if (m_connectedOutput == output)
        return;

    disconnectFrameSource();

    if (output) {
        m_connectedOutput = output;
        // bufferCommitted is emitted from the rendering thread; with AutoConnection
        // Qt delivers it as QueuedConnection to this main-thread receiver, matching
        // the pattern used in waylib's wsurfaceitem.cpp for renderEnd.
        connect(output, &WOutput::bufferCommitted, this, &FpsDisplayManager::onFrameCommitted);
    }
}

void FpsDisplayManager::disconnectFrameSource()
{
    if (m_connectedOutput) {
        disconnect(m_connectedOutput, &WOutput::bufferCommitted,
                   this, &FpsDisplayManager::onFrameCommitted);
        m_connectedOutput = nullptr;
    }
}

void FpsDisplayManager::invalidateCache()
{
    m_cachedOutput = nullptr;
    m_cacheTimestamp = 0;
}

WOutput *FpsDisplayManager::getOutputForWindow() const
{
    if (!m_targetWindow)
        return nullptr;

    qint64 currentTime = QDateTime::currentMSecsSinceEpoch();
    if (m_cachedOutput && (currentTime - m_cacheTimestamp) < kCacheValidityMs) {
        return m_cachedOutput;
    }

    auto renderWindow = qobject_cast<WOutputRenderWindow *>(m_targetWindow);
    if (!renderWindow) {
        return nullptr;
    }

    // Search the QML item tree recursively for WOutputViewport items.
    // renderWindow->children() only returns QObject children of the window
    // (e.g. contentItem), not the nested QQuickItem tree where viewports live.
    QVector<WOutput*> outputs;
    auto viewports = renderWindow->contentItem()->findChildren<WOutputViewport*>();
    for (auto viewport : viewports) {
        if (auto output = viewport->output()) {
            outputs.append(output);
        }
    }

    WOutput *bestOutput = nullptr;
    if (!outputs.isEmpty()) {
        bestOutput = findBestOutput(outputs);
    }

    // Only cache non-null results so that a null (viewport not yet created)
    // is not cached and blocks retry on the next call.
    if (bestOutput) {
        m_cachedOutput = bestOutput;
        m_cacheTimestamp = currentTime;
    }
    return bestOutput;
}
