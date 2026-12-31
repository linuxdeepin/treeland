// Copyright (C) 2025-2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#include "shortcutcontroller.h"

#include "qwayland-server-treeland-shortcut-manager-unstable-v3.h"

#include "common/treelandlogging.h"
#include "input/gesturemanager.h"
#include "input/swipegesture.h"

#include <QKeyEvent>
#include <QKeySequence>
#include <QMetaEnum>
#include <cstdint>

static_assert(
    static_cast<uint32_t>(ShortcutController::KeyPress) ==
        QtWaylandServer::treeland_shortcut_manager_v3::
            keybind_flag_key_press &&
    static_cast<uint32_t>(ShortcutController::KeyRelease) ==
        QtWaylandServer::treeland_shortcut_manager_v3::
            keybind_flag_key_release &&
    static_cast<uint32_t>(ShortcutController::Repeat) ==
        QtWaylandServer::treeland_shortcut_manager_v3::keybind_flag_repeat,
    "treeland-shortcut-manager-v3: protocol's keybind_flag disagree with "
    "Treeland in value");

using BindError = QtWaylandServer::treeland_shortcut_manager_v3::bind_error;

ShortcutController::ShortcutController(QObject *parent, GestureManager *gestures)
    : QObject(parent)
    , m_gestureManager(gestures ? gestures : new GestureManager(this))
{
}

ShortcutController::~ShortcutController()
{
    m_destroying = true;
    clear();
}

const char *ShortcutController::actionName(ShortcutAction action)
{
    const auto meta = QMetaEnum::fromType<ShortcutAction>();
    const char *key = meta.valueToKey(static_cast<int>(action));
    return key ? key : "Unknown";
}

void ShortcutController::unregisterKey(int combined, ShortcutAction action)
{
    auto entry = m_keyMap.find(combined);
    if (entry == m_keyMap.end())
        return;

    entry->remove(action);
    // An emptied key combination must not stay in the map: matchesShortcut()
    // reads the map keys, so a stale entry would still match the event.
    if (entry->isEmpty())
        m_keyMap.erase(entry);
    m_actionCombinedMap.remove(action);
}

uint ShortcutController::registerKey(const QString &name, const QString& key, ShortcutController::KeyFlags keybindFlags, ShortcutAction action)
{
    const int combined = normalizedKeyCombinedFor(key);
    if (combined == 0) {
        return BindError::bind_error_invalid_argument;
    }
    auto keyComb = QKeyCombination::fromCombined(combined);
    if (!isValidShortcutCombination(keyComb)) {
        return BindError::bind_error_invalid_argument;
    }

    if (keybindFlags & ~ShortcutController::KeyFlag::All) {
        return BindError::bind_error_invalid_argument;
    }

    auto &entry = m_keyMap[combined];
    // Per the v3 protocol, bind_key upserts when the same key sequence and
    // action already exists (updating its flags) instead of failing. Re-binding
    // the same name to the same trigger is therefore an in-place flag update,
    // not a name_conflict; name_conflict only applies when the name is already
    // used by a different key+action binding.
    if (entry.contains(action)) {
        const auto &[prevName, flags] = entry[action];
        if (name != prevName && m_deleters.contains(name)) {
            return BindError::bind_error_name_conflict;
        }
        m_deleters.remove(prevName);
        if (prevName != name)
            Q_EMIT shortcutUnregistered(prevName);
        qCInfo(lcTlShortcut).noquote() << "Overriding existing key binding of"
                                 << keyComb << "for action" << actionName(action)
                                 << "by name" << prevName << "with new name" << name << "and flags" << keybindFlags;
    } else if (m_deleters.contains(name)) {
        return BindError::bind_error_name_conflict;
    }
    m_keyMap[combined][action] = std::make_pair(name, keybindFlags);
    m_actionCombinedMap[action] = combined;
    m_deleters[name] = [this, combined, action]() { unregisterKey(combined, action); };
    if (lcTlShortcut().isInfoEnabled()) {
        QStringList flagNames;
        if (keybindFlags.testFlag(ShortcutController::KeyPress)) flagNames << "KeyPress";
        if (keybindFlags.testFlag(ShortcutController::KeyRelease)) flagNames << "KeyRelease";
        if (keybindFlags.testFlag(ShortcutController::Repeat)) flagNames << "Repeat";
        if (flagNames.isEmpty()) flagNames << "None";
        qCInfo(lcTlShortcut).noquote() << "register shortcut:" << key << "->" << name
            << "flags:" << flagNames.join('|');
    }
    Q_EMIT shortcutRegistered(Binding{Binding::Key,
                                     name,
                                     QKeySequence(keyComb).toString(QKeySequence::PortableText),
                                     keybindFlags,
                                     action});
    return 0;
}

uint ShortcutController::registerSwipeGesture(const QString &name, uint finger, SwipeGesture::Direction direction, ShortcutAction action)
{
    if (m_deleters.contains(name)) {
        return BindError::bind_error_name_conflict;
    }

    if (direction == SwipeGesture::Direction::Invalid || finger == 0) {
        return BindError::bind_error_invalid_argument;
    }

    auto gestureKey = std::make_pair(finger, direction);

    if (!m_gestures.contains(gestureKey)) {
        auto gesture = m_gestureManager->registerTouchpadSwipe(
            SwipeFeedBack {
                direction,
                finger,
                [this, gestureKey](bool triggered) {
                    for (const auto& [act, nm] : std::as_const(m_gesturemap[gestureKey]).asKeyValueRange()) {
                        Q_EMIT actionFinished(act, nm, triggered);
                    }
                },
                [this, gestureKey](qreal progress) {
                    for (const auto& [act, nm] : std::as_const(m_gesturemap[gestureKey]).asKeyValueRange()) {
                        Q_EMIT actionProgress(act, progress, nm);
                    }
                }
        });

        if (!gesture) {
            return BindError::bind_error_internal_error;
        }

        connect(gesture, &SwipeGesture::interrupted, this, &ShortcutController::swipeInterrupted);
        m_gestures[gestureKey] = gesture;
    }

    auto &entry = m_gesturemap[gestureKey];

    if (entry.contains(action)) {
        return BindError::bind_error_duplicate_binding;
    }

    entry.insert(action, name);
    m_deleters[name] = [this, gestureKey, action]() {
        auto &entry = m_gesturemap[gestureKey];
        entry.remove(action);
        if (entry.isEmpty()) {
            auto gesture = qobject_cast<SwipeGesture*>(m_gestures.take(gestureKey));
            if (gesture) {
                m_gestureManager->unregisterTouchpadSwipe(gesture);
            }
        }
    };

    if (lcTlShortcut().isInfoEnabled()) {
        static const char *dirNames[] = {"Invalid", "Down", "Left", "Up", "Right"};
        qCInfo(lcTlShortcut).noquote() << "register swipe gesture:" << name
            << "finger:" << finger
            << "direction:" << dirNames[direction]
            << "action:" << actionName(action);
    }
    Q_EMIT shortcutRegistered(
        Binding{Binding::Swipe, name, {}, {}, action, finger, direction});
    return 0;
}

uint ShortcutController::registerHoldGesture(const QString &name, uint finger, ShortcutAction action)
{
    if (m_deleters.contains(name)) {
        return BindError::bind_error_name_conflict;
    }

    if (finger == 0) {
        return BindError::bind_error_invalid_argument;
    }

    auto gestureKey = std::make_pair(finger, SwipeGesture::Direction::Invalid);

    if (!m_gestures.contains(gestureKey)) {
        auto gesture = m_gestureManager->registerTouchpadHold(
            HoldFeedBack {
                finger,
                nullptr,
                [this, gestureKey]() {
                    for (const auto& [act, nm] : std::as_const(m_gesturemap[gestureKey]).asKeyValueRange()) {
                        Q_EMIT actionTriggered(act, nm, true);
                    }
                }
        });

        if (!gesture) {
            return BindError::bind_error_internal_error;
        }

        m_gestures[gestureKey] = gesture;
    }

    auto &entry = m_gesturemap[gestureKey];

    if (entry.contains(action)) {
        return BindError::bind_error_duplicate_binding;
    }

    entry.insert(action, name);
    m_deleters[name] = [this, gestureKey, action]() {
        auto &entry = m_gesturemap[gestureKey];
        entry.remove(action);
        if (entry.isEmpty()) {
            auto gesture = qobject_cast<HoldGesture*>(m_gestures.take(gestureKey));
            if (gesture) {
                m_gestureManager->unregisterTouchpadHold(gesture);
            }
        }
    };

    if (lcTlShortcut().isInfoEnabled()) {
        qCInfo(lcTlShortcut).noquote() << "register hold gesture:" << name
            << "finger:" << finger
            << "action:" << actionName(action);
    }
    Q_EMIT shortcutRegistered(Binding{Binding::Hold,
                                     name,
                                     {},
                                     {},
                                     action,
                                     finger,
                                     SwipeGesture::Direction::Invalid});
    return 0;
}

void ShortcutController::setTriggerTargetProvider(TriggerTargetProvider provider)
{
    m_triggerTargetProvider = std::move(provider);
}

void ShortcutController::unregisterShortcut(const QString &name)
{
    if (m_deleters.contains(name)) {
        m_deleters.take(name)();
        Q_EMIT shortcutUnregistered(name);
    }
}

QList<ShortcutController::Binding> ShortcutController::bindings() const
{
    QList<Binding> result;
    for (const auto &[combined, actions] : m_keyMap.asKeyValueRange()) {
        for (const auto &[action, entry] : actions.asKeyValueRange()) {
            const auto &[name, flags] = entry;
            result.append(Binding{Binding::Key,
                                  name,
                                  QKeySequence(QKeyCombination::fromCombined(combined))
                                      .toString(QKeySequence::PortableText),
                                  flags,
                                  action});
        }
    }
    for (const auto &[gestureKey, actions] : m_gesturemap.asKeyValueRange()) {
        const auto &[finger, direction] = gestureKey;
        for (const auto &[action, name] : actions.asKeyValueRange()) {
            result.append(Binding{direction == SwipeGesture::Direction::Invalid ? Binding::Hold
                                                                              : Binding::Swipe,
                                  name,
                                  {},
                                  {},
                                  action,
                                  finger,
                                  direction});
        }
    }
    return result;
}

bool ShortcutController::matchesShortcut(const QKeyEvent *event) const
{
    return m_keyMap.contains(normalizeKeyCombination(event->keyCombination()).toCombined());
}

bool ShortcutController::dispatchKeyEvent(const QKeyEvent *kevent)
{
    auto combined = normalizeKeyCombination(kevent->keyCombination()).toCombined();
    ShortcutController::KeyFlags keyFlags = (kevent->isAutoRepeat() ? ShortcutController::Repeat : ShortcutController::None)
        | (kevent->type() == QEvent::KeyPress ? ShortcutController::KeyPress : ShortcutController::None)
        | (kevent->type() == QEvent::KeyRelease ? ShortcutController::KeyRelease : ShortcutController::None);

    bool matched = matchesShortcut(kevent);
    if (matched) {
        qCInfo(lcTlShortcut).noquote()
            << "shortcut match:" << QKeySequence(kevent->keyCombination()).toString(QKeySequence::PortableText)
            << (kevent->type() == QEvent::KeyPress ? "press" : "release")
            << (kevent->isAutoRepeat() ? "repeat" : "");
    }
    if (!matched)
        return false;

    // Sample the focus before emitting: the action may switch workspaces or
    // tasks and move the keyboard focus away from the origin window.
    m_lastTriggerTarget = m_triggerTargetProvider ? m_triggerTargetProvider() : 0;

    for (const auto &[action, keybind] : std::as_const(m_keyMap[combined]).asKeyValueRange()) {
        const auto& [name, bindFlags] = keybind;
        // Match if the event flags are a subset of the binding flags.
        // Each shortcut's behavior is determined by its registration flags:
        // KeyPress-only → triggers on press,
        // KeyRelease-only → triggers on release,
        // Both → triggers on both.
        if ((bindFlags & keyFlags) != keyFlags) {
            continue;
        }
        Q_EMIT actionTriggered(action, name, false, keyFlags);
    }
    return true;
}

Qt::KeyboardModifiers ShortcutController::modifierForAction(ShortcutAction action) const
{
    auto it = m_actionCombinedMap.find(action);
    if (it != m_actionCombinedMap.end()) {
        return QKeyCombination::fromCombined(it.value()).keyboardModifiers()
            & (Qt::AltModifier | Qt::MetaModifier | Qt::ControlModifier | Qt::ShiftModifier);
    }
    return Qt::NoModifier;
}

void ShortcutController::clear()
{
    for (const auto& [name, deleter] : m_deleters.asKeyValueRange()) {
        deleter();
        // Dropping the whole registry (session switch) must be visible in the
        // registration stream too, otherwise old bindings look permanently
        // registered. Skip while destructing: receivers may already be gone.
        if (!m_destroying)
            Q_EMIT shortcutUnregistered(name);
    }
    m_deleters.clear();
    m_actionCombinedMap.clear();
}

int ShortcutController::normalizedKeyCombinedFor(const QString &key)
{
    // For all-modifier bindings: Ctrl is a valid modifier but not a valid key.
    const auto seq = QKeySequence::fromString(key.endsWith("+Ctrl") ? key + "+Control" : key,
                                               QKeySequence::PortableText);
    if (seq.count() != 1)
        return 0;
    return normalizeKeyCombination(seq[0]).toCombined();
}

QKeyCombination ShortcutController::normalizeKeyCombination(QKeyCombination combination) {
    Qt::KeyboardModifiers mods = combination.keyboardModifiers();
    Qt::Key key = combination.key(), nornalizedKey = Qt::Key_unknown;

    switch (key) {
        case Qt::Key_Control:
            mods |= Qt::ControlModifier;
            break;
        case Qt::Key_Shift:
            mods |= Qt::ShiftModifier;
            break;
        case Qt::Key_Alt:
            mods |= Qt::AltModifier;
            break;
        case Qt::Key_Meta:
        case Qt::Key_Super_L:
        case Qt::Key_Super_R:
            mods |= Qt::MetaModifier;
            break;
        case Qt::Key_Backtab:
            // Shift+Tab's keysym is ISO_Left_Tab; Qt's QXkbCommon::keysymToQtKey()
            // (waylib only forwards the event) turns it into Key_Backtab, while
            // bindings spell the combination "Shift+Tab". Fold both to one
            // identity so such shortcuts can match.
            mods |= Qt::ShiftModifier;
            nornalizedKey = Qt::Key_Tab;
            break;
        case Qt::Key_AsciiTilde:
            // Shift+` produces the asciitilde keysym, which Qt turns into
            // Key_AsciiTilde, while bindings spell it "Shift+`" (Key_QuoteLeft).
            // Only fold events that already carry Shift; an unshifted asciitilde
            // keeps its own key so it cannot match a Shift+` binding.
            if (mods & Qt::ShiftModifier)
                nornalizedKey = Qt::Key_QuoteLeft;
            else
                nornalizedKey = key;
            break;
        default:
            nornalizedKey = key;
            break;
    }

    return QKeyCombination(mods, nornalizedKey);
}


// Decide whether a normalized (modifiers + key) combination is accepted as a
// valid shortcut. Mirrors dde-daemon's IsGood()/isGoodNoMods()/isGoodModShift().
bool ShortcutController::isValidShortcutCombination(QKeyCombination combination)
{
    const auto normalized = normalizeKeyCombination(combination);
    const Qt::KeyboardModifiers mods = normalized.keyboardModifiers()
        & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier | Qt::ShiftModifier);
    const Qt::Key key = normalized.key();

    // Modifier-only combinations: only Meta is accepted as a standalone shortcut.
    if (key == Qt::Key_unknown)
        return mods == Qt::MetaModifier;

    // Rule 1: Ctrl / Alt / Meta + any non-modifier key.
    if (mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
        return true;

    // Rule 2: Function keys.
    if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
        return true;

    // Rule 3: Misc function keys.
    switch (key) {
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
    case Qt::Key_Pause:
    case Qt::Key_Print:
    case Qt::Key_Insert:
    case Qt::Key_Help:
    case Qt::Key_Menu:
    case Qt::Key_Cancel:
        return true;
    default:
        break;
    }

    // Rule 4: Shift + selected special/navigation keys.
    if (mods == Qt::ShiftModifier) {
        switch (key) {
        case Qt::Key_Space:
        case Qt::Key_Escape:
        case Qt::Key_Tab:
            return true;
        default:
            break;
        }

        if ((key >= Qt::Key_Home && key <= Qt::Key_PageDown)
            || (key >= Qt::Key_Left && key <= Qt::Key_Down))
            return true;
    }

    // Rule 5: Media / browser / hardware keys without modifiers.
    if (mods == Qt::NoModifier) {
        if (key >= Qt::Key_Back && key <= Qt::Key_KeyboardBrightnessDown)
            return true;
        if (key >= Qt::Key_LaunchMail && key <= Qt::Key_Launch9)
            return true;
        if (key >= Qt::Key_MediaPlay && key <= Qt::Key_MediaLast)
            return true;
    }

    return false;
}
