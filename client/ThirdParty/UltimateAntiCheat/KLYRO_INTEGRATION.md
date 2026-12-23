# Klyro integration

This directory contains UltimateAntiCheat from AlSch092, pinned to upstream
commit `9f27a8a2cdf7f66e534f8070a491c093be1ddf68`. See `README.md` and `LICENSE`
for upstream documentation and terms.

Klyro builds the Windows x64 MSVC client with the upstream detection sources.
The integration does not use UAC's TCP service, MAC/hostname reporting, kernel
driver, administrator requirement, or remote data fetches. Its detection lists
are bundled locally. Only generic detection codes are queued for Klyro's
authenticated anti-cheat API; process names, PIDs, addresses, and UAC evidence
strings are not sent. Reports are untrusted and require admin review; they do
not trigger automatic sanctions.

The client asks for explicit, session-only consent before using UAC's hardware
identifier. That identifier contains the Windows account name and a system
volume serial number. It is sent only to an HTTPS API; the server computes an
HMAC using a secret and stores only the resulting hash. Declining skips device
reporting without disabling detection-event reports.

UAC's APC patch and runtime barrier protections activate on the first protected
game launch and remain in effect until the client exits because these upstream
changes cannot be safely reversed; detection monitoring also remains active
until exit. UAC's anti-debugger scan is disabled because its hardware-debugger
check repeatedly suspends the process's other threads, stalling rendering.
Klyro retains the lightweight TLS-layout integrity check but skips UAC's
startup baseline that hashes sections of every loaded module; that baseline
was unnecessary for Klyro's configured checks and delayed game startup.
Win32k system-call blocking is disabled because the GLFW/OpenGL client requires
those Windows GUI calls. The TLS callback's thread-start patch remains disabled
because it runs before game launch and uses an undocumented Windows stack
offset. Runtime section-header changes, image remapping, and module-name
randomization are also disabled because Klyro starts protection after the
renderer is active.

The client uses UAC under AGPL-3.0. Preserve this attribution and license, and
provide the corresponding source for distributed builds. The Klyro source is
available at <https://github.com/klyrox101010/klyro>.
