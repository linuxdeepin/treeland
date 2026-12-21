// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

class QGuiApplication;
class TestDConfigService;
class WaylandServer;

// Shared startup of every target that boots a compositor: the private D-Bus and
// DConfig daemons, the Qt application object and the D-Bus mock services.
namespace TestEnvironment {

// TREELAND_TEST_VERBOSE=1 keeps every log line of the compositor under test and
// of its helper services. Set it when rerunning a failed test locally.
bool verbose();

// Each target boots a whole compositor, and its debug and info output buries
// the one QTest line that explains a failure. Keep warnings and above unless
// the caller asked for everything or chose its own rules. Call it before the
// application object exists: Qt reads QT_LOGGING_RULES once.
void quietLogging();

// Setup runs before QTest starts, so QTest cannot report where it stopped.
// The "SETUP FAIL:" prefix makes that step easy to find in a failed test's
// output.
void reportSetupFailure(const char *format, ...) __attribute__((format(printf, 1, 2)));

// Starts the helper bus and DConfig services, then the Qt application object,
// and waits for the DConfig service to appear on the bus. Returns the
// application, which this environment owns for the rest of the process, or
// nullptr after reporting the step that failed.
QGuiApplication *startServices(int &argc, char *argv[], TestDConfigService &dconfigService);

// Registers the Accounts mock the compositor queries during startup. The
// protocol entry point additionally needs the logind mock. The services stay
// alive for the rest of the process: stopping the bus stops them.
bool registerServices(bool withLogind = false);

// Treeland::Treeland completes initialization asynchronously: WaylandServer is
// only created once the initial user DConfig objects have finished
// initializing. Spins the event loop until then, or reports why it gave up.
WaylandServer *waitForWaylandServer();

} // namespace TestEnvironment
