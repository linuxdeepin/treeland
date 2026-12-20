# XWayland keyboard grab

Production exposes `zwp_xwayland_keyboard_grab_manager_v1` only to known XWayland
connections. An honored grab redirects keyboard and pointer input to its mapped
surface, including pointer positions outside its bounds. It does not dismiss the
client's menu itself. Lock screen, capture selection, move/resize and existing
native grabs take priority.

With `DISABLE_XWAYLAND=ON`, protocol bindings, the waylib manager and the Treeland
controller are excluded from the build, and this test is not registered. Session
input filters receive a null controller in that configuration.

`test_xwayland_keyboard_grab_unstable_v1` uses real C Wayland clients and native
pointer input through the compositor. It checks ordinary-client registry denial,
grab creation, outside motion/button/wheel delivery without delivery to another
Wayland client, normal input after resource destruction, and unmap-time cleanup
without leaking the dismissal button release. It also checks keyboard focus,
inert resources after manager detach and registry binding after reattach.
It also checks that a disabled controller ignores grab requests and resumes an
existing grab when enabled, and that requests naming a seat outside the input
context neither take that seat's focus nor consume primary-seat client input.
A native pointer grab prevents a new protocol grab from taking keyboard focus;
after the native grab ends, normal pointer input resumes the protocol grab, and
destroying it restores the previous keyboard focus.
The reverse transition starts a native pointer grab during a held click and
checks motion delivery and the seat button count after release. A keyboard grab
created and retired on the original press surface must preserve its pointer
focus and deliver the matching release.
A window-switch mode transition checks focus retirement and resumption without
physical input. A nested keyboard grab leaves a held click with its original
surface. The client verifies a fresh click after dismissal and after releasing
a held button in a different session, including both seats’ button counts.

The grabbing client binds wl_pointer v5 and checks that a press and release
from one physical frame arrive together with exactly one pointer frame event.
Motion is interleaved with two real surface frame callbacks so QtQuick's
frame-synchronous hover path is exercised as well. This catches both pointer
enter leakage to the other client and the event-item ownership assertion that
occurs on the following frame after explicit grab routing.
Unmapping the grab window while a button is held also covers the implicit grab of
that press: motion must not hover the client under the pointer, and the swallowed
release must neither reach it nor leave a hover flicker behind.

After verifying denial, the fixture relaxes only the manager's admission filter
so a C client can exercise the production protocol and input paths without
pretending to be the XWayland process. Real XWayland menu integration, modifiers,
multiple seats, lock/drag/IME transitions and restart behavior require additional
coverage; they are not claimed by this test.
