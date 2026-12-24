// Copyright (C) 2026 UnionTech Software Technology Co., Ltd.
// SPDX-License-Identifier: Apache-2.0 OR LGPL-3.0-only OR GPL-2.0-only OR GPL-3.0-only

#pragma once

class QGuiApplication;
class TestDConfigService;
class WaylandServer;
struct passwd;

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

// Terminates the test process without running compositor shutdown code (see
// protocol-test-entry.cpp for why). Flushes stdio and removes the private
// XDG_RUNTIME_DIR created by startServices(), if any, before std::_Exit(code).
[[noreturn]] void exitProcess(int code);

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

// Resolves the local account protocol tests should impersonate for any
// identity that must exist in the real NSS passwd database (the Accounts
// mock, DConfig's per-UID validation, the session bootstrap uid). Prefers
// UID 1000, a conventional desktop account; TREELAND_PROTOCOL_TEST_USE_RUNNING_ACCOUNT=1
// always picks the account actually running the test instead. Falls back to
// the running account when the preferred UID does not exist, and to nullptr
// only if neither resolves.
const passwd *protocolTestAccount();

} // namespace TestEnvironment
