# GIGE-MEL-DEPLOY-005 validation

[Design](GIGE-MEL-DEPLOY-005-design.md) · [Production negative reproduction](GIGE-MEL-DEPLOY-004-validation.md)

## Baseline

Refreshed main at PR #90's merge `7fb71608f171dbaf250df2318bb0a1d5c964c74b`,
tree `432865bd54af03c5c89d224c748f6fb5a7013053`. It includes QA-005/R1/R2,
DEPLOY-003/R1 and the original DEPLOY-004 blocker reproduction. DEPLOY-005
was unused. No physical camera is used.

## Run the controlled delivery test

Enable `GIGE_MEL_BUILD_NATIVE_QUALIFICATION=ON` in an Aravis-only test build
with the native factory enabled. Build `native_qualification_consumer` (which
also builds the distinct qualification provider and both matched profiles).
In a fresh loopback-only network namespace, run CTest serially:

```sh
unshare -Urn sh -ec 'ip link set lo up; exec "$@"' launch \
  ctest --test-dir "$build" -R '^native_qualification_image_delivery$' -V
```

The completion line `DEPLOY005_QUALIFICATION_COMPLETE` requires checked Image
callbacks, payload verification and fixture rebind. Positive completion waits
on observed callbacks, not on a sleep or on native acquisition alone. Negative
cases wait for emitted traffic and increasing lease rejections. The caller
checks the resolved factory and module paths; the instrumented runner audits
the consumer, provider, profiles and actual loaded SDK/GLib closure.

The initial development Debug probe delivered three frames each for mixed
100 and 300 (same native block IDs and times), six for mixed 200 over two
receiver runs, and three each for the integer-only products 100 and 200.
It checked every delivered byte including little-endian binary32/Mono16 and
packed auxiliary extraction from padded native rows. The isolated modes for
missing, invalid, wrong-domain and reception-event time rejected native
leases. Missing and incompatible agreements failed init without acquiring;
an injected destination-port failure refused receiver activation and retired.
Negative oracle controls detect missing publication, timestamp, byte and
product mismatch. Existing provider clock regression/generation tests retain
their authority; neither the gate nor the underlying metadata types changed.

## Limits

Only controlled fixture timing and initial Image delivery are in scope. The
test time does not map any physical integration start, synchronization or
delivery cadence. Strict stopped-only Aravis retirement remains unsupported.
Simultaneous multi-product delivery under buffer pressure and independent
enablement are follow-up work, as is any relocated qualification package.