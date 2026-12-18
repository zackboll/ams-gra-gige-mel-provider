# GIGE-MEL-DEPLOY-005-R1 design

[Original design](GIGE-MEL-DEPLOY-005-design.md) · [R1 validation](GIGE-MEL-DEPLOY-005-R1-validation.md)

This correction changes two test consumers, not the provider or its build and
installation rules. The [original acceptance failure](GIGE-MEL-DEPLOY-005-validation.md)
remains on record. Native payload, agreement, timestamp and retirement behavior
retain the DEPLOY-005 boundaries.

## Drain the observer before asserting Control recreation

The prepared whole-group test checks that unresolved native cleanup still fences
Image enable after Control is destroyed and recreated on the same manager. Its
Health worker pins Control while preparing and publishing a status sample. The
test noticed a status update, dropped its own Control reference, and called
`getControl` without draining the worker. A callback may still hold the old
Control alive. Reusing that live object is correct: product 100 is already
attached, so attaching it a second time returns null. This is not a failure to
retire the prepared receiver group.

Disable Health and drain its publication before dropping the external Control.
Assert that the prior weak reference expired, then perform the original factory
reacquisition, attachment, and rejected enable checks. Keep the existing
unwind guard for assertions raised before the explicit drain. No delays,
attachment retries or production ownership changes are needed.

## Give the admission process an SDK shutdown owner

The native agreement consumer already owns its isolated Aravis discovery state
and binds discovery to loopback. It previously dropped the extra `RTLD_NOLOAD`
reference immediately after setting the interface, without shutting down the
SDK. When the provider unloaded Aravis, LeakSanitizer could no longer see
the SDK's global roots. The original test's missing marker was not evidence of
an admission assertion: a terminal-output diagnostic preserved the complete
marker before the same exit-time leak report.

Follow the existing DEPLOY-004 probe's ownership order. Keep a scoped reference
to the already-loaded Aravis DSO, resolve the setter and shutdown in that copy,
and install a shutdown guard before calling the setter. All fixtures, Controls,
managers and matched modules leave scope first, even on failure. The guard then
calls `arv_shutdown()` before closing the SDK and provider handles. Emit the
original completion line only after the successful path has unwound those
owners. The consumer continues to link neither the provider nor Aravis. No
sanitizer settings, matrix expectations or admission assertions change.

The normal factory still cannot select the qualification time source. The
qualification DSO remains uninstalled; controlled time is not detector time.
Strict stopped-only native Aravis retirement remains unsupported.