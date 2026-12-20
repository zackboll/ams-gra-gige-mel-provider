# GIGE-MEL-INTEGRATE-001 — Validation record

Base main: `74da88832c249d5275664def9ebbcfa066cdb1e0`, tree
`125fab1c05ae0f42e4853d1705175e9240da1971`.

The pre-change rate-limited example was copied out of its source directory and
configured without `GIGE_MEL_SOURCE_ROOT`. CMake exited 1 at line 8:
`Set GIGE_MEL_SOURCE_ROOT to the matching provider checkout`. The same project
also listed provider implementation files and the private `src` include path.
The baseline log is retained under `build/integrate-001/baseline/`.

Qualification uses the stock checksum-pinned Aravis 0.8.36 runtime and a
controlled software fixture, not a physical Cognex or other camera. Its
ordinary provider must reject MEL Image publication without qualified
integration-start timing. DEPLOY-005 controlled delivery is separate evidence.

The installed workflow uses the existing native installation qualification
path and the SDK-free `--profile-sdk-only` mode. Logs and first-attempt results
are retained under `build/integrate-001/`. The MEL inventory is not changed by
this task: 94 applicable, 31 generic, 8 delegated, 19 partial, 26 deliberately
stubbed, 10 unimplemented (39/94 functional, 65/94 surface; delta zero).