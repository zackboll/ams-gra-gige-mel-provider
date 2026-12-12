# Aravis/GLib GCancellable TSan reproducers (GIGE-MEL-QA-001)

These standalone programs isolate the report in which GLib `eventfd` on the
Aravis heartbeat thread was flagged against GLib `write` at device close. They
use only public GLib/GIO and Aravis 0.8.36 interfaces. They contain no
provider, adapter, MEL, Pleora or project test-support code and no TSan
suppression. They are never part of ordinary CTest, install or CI.

| Program and mode | Exercises | Expected |
| --- | --- | --- |
| `glib_cancellable_lifetime cancel-join N` | Aravis heartbeat ordering: `make_pollfd`, poll loop, main `g_cancellable_cancel`, worker `release_fd`, join, unref | Stock GLib: the same `write`/`eventfd`-class report (here `close` versus `write`). Instrumented GLib: clean. |
| `glib_cancellable_lifetime cancel-before N` | Descriptor created after cancellation; no cross-thread `write` | Clean in every configuration |
| `glib_cancellable_lifetime project-race N` | Negative control: unsynchronized project counter | Reported in every configuration |
| `glib_cancellable_lifetime project-fd-conflict N` | Negative control: project `write` to the SDK-owned descriptor outside GLib's lock, unordered with GLib's `close` | Reported in every configuration, including fully instrumented GLib |
| `aravis_gv_close open-close N` | Loopback `ArvGvFakeCamera`, `arv_open_device`, last `g_object_unref` | Stock GLib: exact original `write` (`+0xb8d09`) versus `eventfd` (`+0xb8afa`) report. Instrumented GLib: clean. |
| `aravis_gv_close open-io-close N` | Same, with main-thread GVCP register reads during heartbeat | Same as `open-close` |
| `aravis_gv_close project-race N` | Negative control: unsynchronized project counter across a project thread | Reported in every configuration |

Invalid modes or counts exit 2. Loops have fixed counts, with no
retry-until-pass. `aravis_gv_close` binds UDP 3956 on `lo`: serialize it with
the other loopback tests.

```sh
repo=/home/zboll/git/ams-gra-gige-mel-provider
# Stock libraries (Aravis prefix from scripts/provision_aravis.sh):
PKG_CONFIG_PATH=/home/zboll/sdk/aravis-0.8.36/lib/pkgconfig \
  cmake -S "$repo/tests/repro/aravis_glib_tsan" -B /tmp/qa001-repro-stock -G Ninja
cmake --build /tmp/qa001-repro-stock
TSAN_OPTIONS=halt_on_error=1 /tmp/qa001-repro-stock/aravis_gv_close open-close 5   # reproduces, exit 66

# Instrumented GLib + Aravis (scripts/provision_tsan_dependencies.sh PREFIX ...):
PKG_CONFIG_PATH=PREFIX/lib/pkgconfig \
  cmake -S "$repo/tests/repro/aravis_glib_tsan" -B /tmp/qa001-repro-tsan -G Ninja
cmake --build /tmp/qa001-repro-tsan
python3 "$repo/scripts/instrumented_tsan_lane.py" --target aravis-open-close \
  --executable /tmp/qa001-repro-tsan/aravis_gv_close --prefix PREFIX \
  --log /tmp/aravis-open-close.log --record /tmp/aravis-open-close.json
```

The runner's named targets (QA-001-R1) fix the executable, mode, count and exact
completion line: `aravis-open-close`, `aravis-open-io-close`,
`glib-cancel-join`, `glib-cancel-before` and the `control-*` race probes. The
caller cannot choose arguments or markers. See the
[R1 design](../../../docs/tasks/GIGE-MEL-QA-001-R1-design.md).

Building with `-DREPRO_SANITIZERS=` gives the uninstrumented functional
control. Every mode completes and exits 0 there. The negative controls are
sanitizer probes, not functional failures. Results and limits are recorded in
[GIGE-MEL-QA-001 validation](../../../docs/tasks/GIGE-MEL-QA-001-validation.md).