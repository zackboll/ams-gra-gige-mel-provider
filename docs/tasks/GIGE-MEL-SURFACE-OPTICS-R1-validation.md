# GIGE-MEL-SURFACE-OPTICS-R1 — Reservation-control correction

## Original campaign (failed; retained)

The [Path A candidate](GIGE-MEL-SURFACE-OPTICS-validation.md) was
`ef039f8b43d734a11d2a91763fdeed73a0360500`, tree
`1895657a58fa587be02af4bf1eeaa30f09c885a4`. Its service is stopped and
`build/surface-optics/candidate/terminal.txt` records exit 1. Integrity and
documentation passed. The unmodified static test passed and three controls
(geometry, count, sibling routing) failed their intended assertions. The
no-reservation mutant timed out in 30.1261 seconds (JUnit `Timeout`), so the
gate failed; the restored case and all 23 later gates did not run. None of
this is superseded in the original evidence directory.

SHA-256 of selected original artifacts (full manifest under
`build/surface-optics-r1/preserved/original.sha256`):

| Original artifact | SHA-256 |
| --- | --- |
| `terminal.txt` | `41b235c72aaae686a0a83dac9d0d550393e674705df0532ef64ba2820a9bf118` |
| `integrated-ledger.tsv` | `0682a110723b9a747e5afdaf8683c2d33649b946677dd8aeb2eee3abb1d38fd3` |
| `identity-before.txt`, `identity-after.txt` | `38a39dc3f13e6eaeab694c2b2efe801db04292c072f06fecee1800653ffd30e7` |
| `negative-controls.log` | `127e2aa74284ca37205c56dd995d5ae37753b98d9f6962ca2f0191dabf72fc59` |
| `negative/no-reservation.log` | `89ce9c7d2eadad840462ffdaa5ae5e265c527b5f4567d1e1816f44d81b494833` |
| `negative/no-reservation.diff` | `ebd2c84c8e5790a32c0825bcd88685c7c4b7705251af42f2977948fa11495dfc` |

The preserved driver ran CTest with `--test-dir` pointing at
`build/surface-optics/candidate/negative/build`, `--output-on-failure`,
`--output-junit` pointing at `negative/no-reservation.xml` and
`-R '^provider_static_optical_metadata$'`. The original mutation replaced
`admit_callback(bad_pixel_callback_);` with `(void)0;` but left
`invoke(bad_pixel_callback_, snapshot, nullptr, true);` unchanged.

## Diagnosis

`admit_callback()` locks the callback mutex and `admit_callback_locked()`
increments the count. `invoke(..., true)` skips normal admission and assumes
that increment exists; its release guard always decrements and signals.
`detach_locked()` closes admission and then waits for the count to reach zero.
The original mutant created an unpaired decrement of the `size_t` counter.
This is not a production defect or an acceptable mutation of early admission.

Disposable instrumentation in `build/surface-optics-r1/diagnostic/` retains
the exact original mutated bytes' hashes and instrumentation patches. The
full diagnostic trace shows ordinary static publications decrementing from
zero to `18446744073709551615`, followed by detach attempting to drain that
value. A diagnostic-only six-second wait bound allowed observation past the
first such wait; multiple such waits consumed the initial 20-second outer
bound. That diagnostic attempt is retained, not a passing control.
The isolated drain scenario separately showed: registration entered, the
mutation omitted reservation, the operation lock was released, the *consumer*
barrier was entered, detach saw zero and completed, the drain assertion
failed, the scope guard released the consumer before future destruction,
the consumer returned, the bogus reservation wrapped, and registration
completed. The isolated diagnostic exited 1 normally with the diagnostic-only
watchdog in place. It shows both why the drain assertion was missing and why
other teardown in the original all-scenarios run hung. There was no evidence
that the test left its gate unreleased on the isolated original failure path.

## Corrected test and balanced control

The executable candidate changes only:

- `src/provider/image_channel.cpp`: one test-seam macro at the end of the
  operation-locked block, before dispatch. The production definition expands
  to a no-op; the reservation, dispatch and bookkeeping are unchanged.
- `src/provider_test_seams.hpp`: one private event on the existing thread-local
  hook. No installed header or callback API changes.
- `tests/provider_static_optical_tests.inc`: wait for the pre-dispatch event;
  observe either `detach_waiting` or actual detach completion. Release both
  gates and collect worker results before asserting the absence of early
  retirement. The scope guard also opens both gates on exceptional exit before
  the async futures are destroyed. The positive witness checks that detach is
  pending both before dispatch and while the callback holds its copied payload;
  it still checks exact delivery, reentry, retired handle and replacement.

The disposable control removes the early `admit_callback()` and calls ordinary
`invoke(callback, snapshot)`. Ordinary invoke checks detach under the callback
mutex and increments only on admission. The mutant's detach completes while
dispatch is paused, so the callback is suppressed without decrementing a
nonexistent reservation. Required result: executable exit 1, CTest exit 8
with a normal JUnit failure and the exact diagnostic:

```text
static defects: reservation violation: detach completed before dispatch; callback suppressed; workers joined
```

The runner requires exact application, a successful build, a normal failure
for the selected test and the expected diagnostic. It verifies whole-source
restoration before the restored run. Geometry, count and routing mutations
retain their original definitions and assertion requirements; they are rerun
once because the test executable changed. Malformed mutations and diagnostic
runs are never credited as passing qualification.

## Qualification applicability

Raw preflight, control and campaign results live under
`build/surface-optics-r1/`. The candidate identity and expected/actual 26-gate
inventory are recorded in `candidate/`. The original failed campaign remains
separate. Qualification and delivery require a passing terminal record and
applicable inputs for every gate; no unexecuted gate is claimed here.

Path A remains fixed, zero-offset Image only with no mutable timing. Legacy
known-empty behavior, unsupported optical operation dispositions, and Track,
Instrumentation, Cognex time provenance and hardware BIT blockers are unchanged.
No physical optics or camera qualification is claimed. Completeness remains
40/94 functional (42.6%), 66/94 surface (70.2%); `BadPixelList` stays PARTIAL.