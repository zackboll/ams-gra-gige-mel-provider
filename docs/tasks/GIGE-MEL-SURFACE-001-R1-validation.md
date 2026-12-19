# GIGE-MEL-SURFACE-001-R1 — Installed traceability validation

## Reviewed failure

PR #92 was at `4025c4c8dfb4de519b4fc29d9699d1a935f72083` (tree
`f475f1ee11c9fc6a96a969955c2f94d8f0d67c9c`); refreshed `origin/main` was
`6ac2da9a96395200edb43ac83327c8e592ff9a00`. Both GCC Debug jobs passed
80 SDK-free and 94 native CTests, then failed the tests-disabled Release
relocation step with:

```text
FAIL: qualification leakage: share/doc/ams-gra-gige-mel-provider/docs/traceability/buffer.json
```

| Workflow | Original failed job | Raw job log SHA-256 |
| --- | --- | --- |
| [PR run 50396674185](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/50396674185) | [155488345156](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/50396674185/job/155488345156) | `9473b51af2e58831ddea8b7f6a0cc8edc8379b6d19e7b531bbabc8125f1b48a4` |
| [Push run 50396665735](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/50396665735) | [155488317994](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/50396665735/job/155488317994) | `22dc2057f4ea07ae0df0a3ded1a17308e6070808d68c081bc95eb27c9e1831c3` |

Both original logs were downloaded from the Actions job logs API and retained
under the ignored `build/surface-001-r1-evidence/` directory. The original
[SURFACE-001 validation record](GIGE-MEL-SURFACE-001-validation.md) is unchanged.

## Cause and correction

`reject_qualification_leaks()` scanned JSON as raw bytes and found the
`native_qualification` marker in a source citation. CMake installs these
records as documentation under `share/doc/ams-gra-gige-mel-provider/docs/traceability/`,
not as deployment settings or qualification artifacts. There are 13 instances
of `tests/native_qualification_consumer/main.cpp`, all operation `evidence[].path`
values in five records:

| Installed record | Citations | Operations |
| --- | ---: | --- |
| `buffer.json` | 1 | `Buffer.release` |
| `channel.json` | 4 | `Channel.registerBuffer`, `Channel.unregisterBuffer`, `Channel.enable`, `Channel.disable` |
| `control.json` | 4 | `Control.init`, `Control.getCapabilities`, `Control.attachChannel`, `Control.detachChannel` |
| `factories.json` | 3 | `API_Manager.getAPI_Manager`, `Control.getControl`, `Buffer.getBuffer` |
| `image.json` | 1 | `ImageListener.onImage` |

The checker allows only the exact quoted citation for these five named files
at that installed path. The file must be a regular non-executable, non-symlink,
byte-identical copy of the source record; the parsed version 1 record must
account for every quoted occurrence as an evidence path. Only those bytes are
ignored for the content match. Filename, symlink-target and remaining content
checks are unchanged, as is the existing Markdown treatment. Neither the
installed inventory nor the installation rules changed.

## Executed validation

| Check | Result |
| --- | --- |
| Reviewed checker | Rejected each of the five records staged individually; also reproduced the exact hosted error on the actual tests-disabled Release install. The new positive regression failed on the reviewed checker. |
| Focused SDK-free regression (four tests, also registered as `native_install_isolation_verifier`) | Accepted the full inventory. Rejected runtime settings, the same record at other names and locations, changed bytes, a source-identical record with a misplaced citation or another qualification marker, and binary, executable or symlink substitutions at the expected path. |
| Hosted-equivalent relocated production path | GCC 14.2 Release, tests and qualification disabled, Aravis 0.8.36 copied to a separate runtime prefix. `qualify_native_install.py --agreement-admission` passed common and native package/loader checks, including missing-SDK rejection and `DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE`. All 14 installed inventory JSON files were byte-identical to source. |
| DEPLOY-005 coexistence and production isolation | Separate Release build with the qualification target present. `--agreement-admission --timestamp-blocker` passed artifact identity and build-graph separation, normal production installation, renamed qualification ELF rejection, and injected qualification configuration rejection. All four production DEPLOY-004 cases still rejected unqualified time (zero Image callbacks; Start/Stop restored). |
| Existing DEPLOY-005 focused delivery test | `ctest -R '^native_qualification_image_delivery$' -V` passed once and emitted `DEPLOY005_QUALIFICATION_COMPLETE` with test-generated integration-start time. The host granted 212992 bytes against the requested 4194304-byte GVSP receive buffer, producing warnings but not invalidating this run. |
| Traceability, completeness and evidence | Exact upstream checkouts: 125 reconciled declarations and type seams, 13 traceability and 11 completeness negative controls rejected. The joined and checked-in JSON parsed. The evidence index verified 106 entries and rejected five negative controls. |
| Documentation and integrity | SDK-free Doxygen 1.14.0 target validated 55 authored pages, 1201 HTML pages and 124 source browsers with the existing GenTL parser warning only. Upstream (120 files), pinned JSON dependency (two files), proprietary-content/history, proprietary guard tests, and whitespace checks passed. |

Completeness remains **38/94 (40.4%) functional** and **62/94 (66.0%) surface**:
30 generic, 8 delegated, 22 partial, 24 stubbed and 10 unimplemented. The
24 not-applicable operations and seven excluded function-pointer type seams
remain outside the denominator.

## Scope and qualified identity

The qualified correction is commit `0be7cf3a4b4a22a7f89c07251fcc00e895240756`
(tree `0b7262340d00a24fe3bdb5ac8cf2f94a56764052`). The follow-up commit adds
this validation record only; the final PR head and tree are reported at handoff.
The correction changes only the checker and SDK-free test registration/fixtures.
Production sources, public MEL interfaces, deployment schema, acquisition,
qualification clock, and sanitizer configuration are unchanged. This validation
does not rerun the historical acquisition stress or sanitizer campaigns, qualify
a physical camera or Pleora SDK, or establish production timestamp delivery.