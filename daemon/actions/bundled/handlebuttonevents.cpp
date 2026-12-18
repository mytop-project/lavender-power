/*
 *   SPDX-FileCopyrightText: 2010 Dario Freddi <drf@kde.org>
 *   SPDX-FileCopyrightText: 2015 Kai Uwe Broulik <kde@privat.broulik.de>
 *
 *   SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "handlebuttonevents.h"
#include "handlebuttoneventsadaptor.h"

#include <PowerDevilProfileSettings.h>
#include <powerdevil_debug.h>
#include <powerdevilcore.h>

#include <QAction>

#include <KActionCollection>
#include <KIdleTime>
#include <KLocalizedString>


#include <KGlobalAccel>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <Kirigami/Platform/TabletModeWatcher>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

static constexpr std::chrono::milliseconds s_minIdleTimeWithWakeups = 30s;

namespace PowerDevil::BundledActions
{
HandleButtonEvents::HandleButtonEvents(QObject *parent)
    : Action(parent)
{
    new HandleButtonEventsAdaptor(this);
    // We enforce no policies here - after all, we just call other actions - which have their policies.
    setRequiredPolicies(PowerDevil::PolicyAgent::None);
    connect(core()->lidController(), &LidController::lidClosedChanged, this, &HandleButtonEvents::onLidClosedChanged);

    KActionCollection *actionCollection = new KActionCollection(this);
    actionCollection->setComponentDisplayName(i18nc("Name for powerdevil shortcuts category", "Power Management"));

    KGlobalAccel *accel = KGlobalAccel::self();

    QAction *globalAction = actionCollection->addAction(u"Sleep"_s);
    globalAction->setText(i18nc("@action:inmenu Global shortcut", "Suspend"));
    accel->setGlobalShortcut(globalAction, Qt::Key_Sleep);
    connect(globalAction, &QAction::triggered, this, &HandleButtonEvents::sleep);

    globalAction = actionCollection->addAction(u"Hibernate"_s);
    globalAction->setText(i18nc("@action:inmenu Global shortcut", "Hibernate"));
    accel->setGlobalShortcut(globalAction, Qt::Key_Hibernate);
    connect(globalAction, &QAction::triggered, this, &HandleButtonEvents::hibernate);

    globalAction = actionCollection->addAction(u"PowerOff"_s);
    globalAction->setText(i18nc("@action:inmenu Global shortcut", "Power Off"));
    auto powerButtonMode = [globalAction](bool isTablet) {
        if (!isTablet) {
            KGlobalAccel::self()->setGlobalShortcut(globalAction, Qt::Key_PowerOff);
        } else {
            KGlobalAccel::self()->setGlobalShortcut(globalAction, QList<QKeySequence>());
        }
    };
    auto interface = Kirigami::Platform::TabletModeWatcher::self();
    connect(interface, &Kirigami::Platform::TabletModeWatcher::tabletModeChanged, globalAction, powerButtonMode);
    powerButtonMode(interface->isTabletMode());
    connect(globalAction, &QAction::triggered, this, &HandleButtonEvents::powerOffButtonTriggered);

    globalAction = actionCollection->addAction(u"PowerDown"_s);
    globalAction->setText(i18nc("@action:inmenu Global shortcut, used for long presses of the power button", "Power Down"));
    accel->setGlobalShortcut(globalAction, Qt::Key_PowerDown);
    connect(globalAction, &QAction::triggered, this, &HandleButtonEvents::powerDownButtonTriggered);

    QDBusConnection::sessionBus().connect(u"org.mytop.Carabiner"_s,
                                          u"/org/mytop/Carabiner"_s,
                                          u"org.mytop.Carabiner"_s,
                                          u"DisplaysChanged"_s,
                                          this,
                                          SLOT(checkOutputs()));
    checkOutputs();

    if (!core()->lidController()->isLidClosed()) {
        m_oldKeyboardBrightness = core()->keyboardBrightnessController()->brightness();
    }
    connect(core()->keyboardBrightnessController(),
            &KeyboardBrightnessController::brightnessInfoChanged,
            this,
            [this](const BrightnessLogic::BrightnessInfo &brightnessInfo) {
                // By the time the lid close is processed, the backend brightness will already be updated.
                // That's why we track the brightness here as long as the lid is open.
                if (!core()->lidController()->isLidClosed()) {
                    m_oldKeyboardBrightness = brightnessInfo.value;
                }
            });

    m_wakeupCheckTimer.setSingleShot(true);
    connect(core()->suspendController(), &SuspendController::resumeFromSuspend, this, &HandleButtonEvents::onResumeFromSuspend);
    connect(&m_wakeupCheckTimer, &QTimer::timeout, this, &HandleButtonEvents::checkWakeup);

    m_delayedDisplayHotunplugTimer.setSingleShot(true);
    connect(&m_delayedDisplayHotunplugTimer, &QTimer::timeout, this, &HandleButtonEvents::reactToDisplayHotunplug);
}

HandleButtonEvents::~HandleButtonEvents()
{
}

bool HandleButtonEvents::isSupported()
{
    // we handles keyboard shortcuts in our button handling, users always have a keyboard
    return true;
}

void HandleButtonEvents::onProfileUnload()
{
    m_lidAction = PowerDevil::PowerButtonAction::NoAction;
    m_powerButtonAction = PowerDevil::PowerButtonAction::NoAction;
}

void HandleButtonEvents::onIdleTimeout(std::chrono::milliseconds timeout)
{
    if (timeout == s_minIdleTimeWithWakeups) {
        qCDebug(POWERDEVIL) << "HandleButtonEvents going back to suspend on timeout";
        processAction(m_sleepButtonAction);
    }
}

void HandleButtonEvents::onWakeupFromIdle()
{
    qCDebug(POWERDEVIL) << "HandleButtonEvents cleaning up timer";
    unregisterIdleTimeouts();
}

void HandleButtonEvents::onLidClosedChanged(bool closed)
{
    if (closed) {
        if (m_oldKeyboardBrightness.has_value()) {
            core()->keyboardBrightnessController()->setBrightness(0);
        }

        if (!m_displaysKnown) {
            // triggering the lid closed action now might suspend the system even though it just started up
            // once there's a screen configuration, checkOutputs will call this method again if needed
            return;
        }
        if (!triggersLidAction()) {
            qCWarning(POWERDEVIL) << "Lid action was suppressed because an external monitor is present";
            return;
        }

        processAction(m_lidAction);
    } else {
        // When we restore the keyboard brightness before waking up, we shouldn't conflict
        // with dimdisplay or dpms also messing with the keyboard.
        if (m_oldKeyboardBrightness.has_value() && m_oldKeyboardBrightness > 0) {
            core()->keyboardBrightnessController()->setBrightness(m_oldKeyboardBrightness.value());
        }
    }
}

void HandleButtonEvents::processAction(PowerDevil::PowerButtonAction action)
{
    // Basically, we simply trigger other actions :)
    switch (action) {
    case PowerDevil::PowerButtonAction::TurnOffScreen:
        // Turn off screen
        triggerAction(u"DPMSControl"_s, u"TurnOff"_s);
        break;
    case PowerDevil::PowerButtonAction::ToggleScreenOnOff:
        // Toggle screen on/off
        triggerAction(u"DPMSControl"_s, u"ToggleOnOff"_s);
        break;
    default:
        triggerAction(u"SuspendSession"_s, qToUnderlying(action));
        break;
    }
}

void HandleButtonEvents::triggerAction(const QString &action, const QVariant &type)
{
    PowerDevil::Action *helperAction = core()->action(action);
    if (helperAction) {
        helperAction->trigger({
            {QStringLiteral("Type"), type},
            {QStringLiteral("Explicit"), true},
        });
    }
}

bool HandleButtonEvents::loadAction(const PowerDevil::ProfileSettings &profileSettings)
{
    m_lidAction = static_cast<PowerDevil::PowerButtonAction>(profileSettings.lidAction());
    m_triggerLidActionWhenExternalMonitorPresent = !profileSettings.inhibitLidActionWhenExternalMonitorPresent();
    m_powerButtonAction = static_cast<PowerDevil::PowerButtonAction>(profileSettings.powerButtonAction());
    m_powerDownButtonAction = static_cast<PowerDevil::PowerButtonAction>(profileSettings.powerDownAction());

    constexpr auto NoAction = PowerDevil::PowerButtonAction::NoAction;
    if (m_lidAction == NoAction || m_powerButtonAction == NoAction || m_powerDownButtonAction == NoAction) {
        return false;
    }

    checkOutputs();

    return true;
}

int HandleButtonEvents::lidAction() const
{
    return qToUnderlying(m_lidAction);
}

bool HandleButtonEvents::triggersLidAction() const
{
    return m_triggerLidActionWhenExternalMonitorPresent || !m_externalMonitorPresent.value_or(false);
}

void HandleButtonEvents::powerOffButtonTriggered()
{
    processAction(m_powerButtonAction);
}

void HandleButtonEvents::powerDownButtonTriggered()
{
    processAction(m_powerDownButtonAction);
}

void HandleButtonEvents::hibernate()
{
    processAction(m_hibernateButtonAction);
}

void HandleButtonEvents::sleep()
{
    processAction(m_sleepButtonAction);
}

void HandleButtonEvents::checkOutputs()
{
    // Any enabled display that is not the built-in panel counts as an external monitor.
    auto call = QDBusMessage::createMethodCall(u"org.mytop.Carabiner"_s, u"/org/mytop/Carabiner"_s, u"org.mytop.Carabiner"_s, u"GetDisplays"_s);
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusMessage reply = w->reply();
        const bool old_triggersLidAction = triggersLidAction();
        const std::optional<bool> oldExternalMonitorPresent = m_externalMonitorPresent;
        bool external = false;
        if (reply.type() == QDBusMessage::ErrorMessage) {
            qCWarning(POWERDEVIL) << "Could not read the displays from Carabiner:" << reply.errorMessage();
        } else {
            const QDBusArgument arg = reply.arguments().value(0).value<QDBusArgument>();
            arg.beginArray();
            while (!arg.atEnd()) {
                QString name;
                bool enabled = false;
                bool internal = false;
                bool lidDisabled = false;
                arg.beginStructure();
                arg >> name >> enabled >> internal >> lidDisabled;
                arg.endStructure();
                if (enabled && !internal) {
                    external = true;
                }
            }
            arg.endArray();
        }
        m_displaysKnown = true;
        m_externalMonitorPresent = external;

        if (old_triggersLidAction != triggersLidAction() || !oldExternalMonitorPresent.has_value()) {
            Q_EMIT triggersLidActionChanged(triggersLidAction());

            // when the lid is closed but we don't suspend because of an external monitor but we then
            // unplug said monitor, re-trigger the lid action (Bug 379265)

            // this shouldn't be done immediately though, as (especially with docks) displays can trigger
            // very temporary hotunplug events that don't correspond to the user actually unplugging
            // the display(s) - see bug 486328
            // The 2s were chosen to match a similar workaround in KWin
            m_delayedDisplayHotunplugTimer.start(2s);
        }
    });
}

void HandleButtonEvents::onResumeFromSuspend()
{
    // We start with type of resume, if we find we don't like we ask it to suspend directly.
    const auto wakeupType = core()->suspendController()->lastWakeupType();
    if (wakeupType & SuspendController::WakeupSource::Network || wakeupType & SuspendController::WakeupSource::Telephony
        || wakeupType & SuspendController::WakeupSource::Timer) {
        qCDebug(POWERDEVIL) << "HandleButtonEvents wakeupType" << wakeupType << "waiting for user input now";
        // drop the timeouts of a previous dark wakeup, KIdleTime would reuse the one that already fired
        unregisterIdleTimeouts();
        // set idle timeout of 30s, if we don't get any activity from user, we shut down
        // This is also enough time for consumer of such wakeup events to register a user activity
        // and wakeup system fully (DPMS on).
        registerIdleTimeout(s_minIdleTimeWithWakeups);
        // we register dummy timeout to provide a next onWakeupFromIdle event, which is provided only
        // after an actual idle timeout has been reached, if we just have one timer, we will get it only
        // after system is idle 30s. Which would mean even if user interacts with system, it would not
        // notify action and we would not clear out idle timeout, this though is probably use-case that
        // should be integrated in KIdleTime, a way to setup a oneshot idle timeout which cancels on any
        // user activity.
        registerIdleTimeout(1s);
        return;
    }
    // if resume is not from those sources, we do regular lid related checking
    // don't check wakeup immediately, give the system some time to detect external screens
    m_wakeupCheckTimer.start(10s);
}

void HandleButtonEvents::checkWakeup()
{
    if (!triggersLidAction() || !core()->lidController()->isLidClosed()) {
        return;
    }
    if (m_lidAction != PowerButtonAction::Sleep && m_lidAction != PowerButtonAction::Hibernate) {
        return;
    }
    // if the lid is still closed and no external monitor is connected,
    // then this must've been an unintended wakeup caused by firmware bugs,
    // hardware quirks or whatever -> just suspend again
    processAction(m_lidAction);
}

void HandleButtonEvents::reactToDisplayHotunplug()
{
    // the lid and output states might've changed since the timer was started
    if (!triggersLidAction() || !core()->lidController()->isLidClosed()) {
        return;
    }
    processAction(m_lidAction);
}
}

#include "moc_handlebuttonevents.cpp"
